package space.nuvio.nativelegacy

import kotlin.math.abs
import kotlin.math.roundToLong

// AUDIO FROM ANOTHER SOURCE (donor): C's DoaAndMapa (src/dts/doador_android.h)
// in microseconds, with the time arithmetic the donor period needs. Pure
// Kotlin (no Android, no Media3): DoadorMapaTest covers it on the JVM.
//
// file = k * donor + desloc, per stretch. origem 0 = donor audio, 1 = the
// file's own track arqId (follow: another cut), 2 = silence. The stretches are
// normalized here so that every file time falls in exactly one of them: the
// first covers anything before it, holes between stretches and the tail after
// a finite last stretch become silence (origem 2), overlaps are cut.
internal class DoaMapa private constructor(
    val k: Double,
    val arqId: Int,
    val iniUs: LongArray,
    val fimUs: LongArray,       // exclusive; Long.MAX_VALUE = to the end
    val deslUs: LongArray,
    val origem: IntArray,
) {
    val n: Int get() = iniUs.size

    companion object {
        const val DOADOR = 0
        const val ARQUIVO = 1
        const val SILENCIO = 2
        const val FIM = Long.MAX_VALUE
        // A stretch change whose donor positions differ by less than this is
        // continuous: no skip or seek in the donor, only the new offset.
        const val CONTINUO_US = 40_000L
        // Forward jumps up to this are taken by reading on (dropping samples);
        // farther ones seek the donor.
        const val PULO_LEITURA_US = 15_000_000L
        // classificar()
        const val EMITIR = 0
        const val ANTES = 1
        const val DEPOIS = 2

        val PADRAO = criar(1.0, 0.0, DoubleArray(0), DoubleArray(0), DoubleArray(0), IntArray(0), -1)

        private fun us(s: Double): Long = (s * 1_000_000.0).roundToLong()

        /** The JNI arguments of NvPlayer.doadorMapa (seconds), validated. */
        fun criar(k: Double, desloc: Double, ini: DoubleArray, fim: DoubleArray, desl: DoubleArray,
                  origem: IntArray, arqId: Int): DoaMapa {
            val kk = if (k.isFinite() && k > 0.01 && k < 100.0) k else 1.0
            val n = minOf(ini.size, fim.size, desl.size, origem.size)
            if (n == 0) {
                return DoaMapa(kk, arqId, longArrayOf(Long.MIN_VALUE), longArrayOf(FIM),
                    longArrayOf(if (desloc.isFinite()) us(desloc) else 0L), intArrayOf(DOADOR))
            }
            data class T(val ini: Long, val fim: Long, val desl: Long, val origem: Int)
            val brutos = (0 until n).map { i ->
                val a = if (ini[i].isFinite()) us(ini[i]) else 0L
                val b = if (!fim[i].isFinite() || fim[i] <= 0.0) FIM else us(fim[i])
                T(a, b, if (desl[i].isFinite()) us(desl[i]) else 0L, origem[i].takeIf { it in 0..2 } ?: SILENCIO)
            }.filter { it.fim > it.ini }.sortedBy { it.ini }
            if (brutos.isEmpty()) return criar(kk, desloc, DoubleArray(0), DoubleArray(0), DoubleArray(0), IntArray(0), arqId)
            val out = ArrayList<T>(brutos.size * 2 + 1)
            for ((i, t) in brutos.withIndex()) {
                var a = if (i == 0) Long.MIN_VALUE else t.ini
                val anterior = out.lastOrNull()
                if (anterior != null) {
                    if (anterior.fim == FIM) break
                    if (a < anterior.fim) a = anterior.fim
                    else if (a > anterior.fim) out.add(T(anterior.fim, a, anterior.desl, SILENCIO))
                }
                if (t.fim <= a) continue
                out.add(T(a, t.fim, t.desl, t.origem))
            }
            val ultimo = out.last()
            if (ultimo.fim != FIM) out.add(T(ultimo.fim, FIM, ultimo.desl, SILENCIO))
            return DoaMapa(kk, arqId, LongArray(out.size) { out[it].ini }, LongArray(out.size) { out[it].fim },
                LongArray(out.size) { out[it].desl }, IntArray(out.size) { out[it].origem })
        }
    }

    /** Donor sample time -> file time, with stretch j's offset. */
    fun arquivoUs(doadorUs: Long, j: Int): Long = (k * doadorUs).roundToLong() + deslUs[j]

    /** File time -> donor time, with stretch j's offset. */
    fun doadorUs(arquivoUs: Long, j: Int): Long = ((arquivoUs - deslUs[j]) / k).roundToLong()

    /** The stretch holding file time t (every t has one). */
    fun trecho(tUs: Long): Int {
        var lo = 0
        var hi = n - 1
        while (lo < hi) {
            val mid = (lo + hi + 1) ushr 1
            if (iniUs[mid] <= tUs) lo = mid else hi = mid - 1
        }
        return lo
    }

    /** First stretch at or after j that plays donor audio, -1 none. */
    fun proximoDoador(j: Int): Int {
        for (i in j.coerceAtLeast(0) until n) if (origem[i] == DOADOR) return i
        return -1
    }

    /** True when the map has stretches that play the file's own track. */
    fun segue(): Boolean = origem.any { it == ARQUIVO }

    /** Where the donor reads from for stretch L: its start, or t itself when t is inside L. */
    fun inicioDoadorUs(l: Int, tUs: Long): Long {
        val de = if (tUs >= iniUs[l] && tUs < fimUs[l]) tUs else maxOf(iniUs[l], 0L)
        return doadorUs(de, l).coerceAtLeast(0L)
    }

    /** Seek to file time t: the stretch t is in, the donor stretch to position the donor for
     *  (t's own, or the next one that plays donor audio) and the donor time to seek to.
     *  doadorUs = -1 when no donor audio follows t. */
    class Busca(val trecho: Int, val doador: Int, val doadorUs: Long)

    fun busca(tUs: Long): Busca {
        val j = trecho(tUs)
        val l = proximoDoador(j)
        return if (l < 0) Busca(j, -1, -1L) else Busca(j, l, inicioDoadorUs(l, tUs))
    }

    /** Moving the donor from the end of stretch j (positioned with j's offset) to the start of
     *  donor stretch l: 0 continuous, >0 forward by that many us, <0 backward. */
    fun saltoUs(j: Int, l: Int): Long {
        if (j == l) return 0L
        val deUs = if (fimUs[j] == FIM) return 0L else doadorUs(fimUs[j], j)
        val paraUs = inicioDoadorUs(l, iniUs[l])
        val d = paraUs - deUs
        return if (abs(d) < CONTINUO_US) 0L else d
    }

    /** What to do with a sample of the source playing stretch j, at file time t:
     *  EMITIR (inside j), ANTES (before j: drop), DEPOIS (at or past j's end: stretch over). */
    fun classificar(tUs: Long, j: Int): Int = when {
        tUs < iniUs[j] -> ANTES
        tUs >= fimUs[j] -> DEPOIS
        else -> EMITIR
    }

    override fun toString(): String = buildString {
        append("k=").append("%.6f".format(java.util.Locale.US, k)).append(" arq=").append(arqId).append(" trechos=")
        for (i in 0 until n) {
            if (i > 0) append(' ')
            append(if (iniUs[i] == Long.MIN_VALUE) "-" else (iniUs[i] / 1000).toString()).append('-')
            append(if (fimUs[i] == FIM) "" else (fimUs[i] / 1000).toString())
            append(':').append(origem[i]).append('@').append(deslUs[i] / 1000)
        }
    }
}
