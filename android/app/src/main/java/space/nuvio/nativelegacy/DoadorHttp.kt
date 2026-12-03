package space.nuvio.nativelegacy

import android.net.Uri
import android.os.SystemClock
import android.util.Log
import androidx.media3.common.C
import androidx.media3.common.util.UnstableApi
import androidx.media3.datasource.BaseDataSource
import androidx.media3.datasource.DataSource
import androidx.media3.datasource.DataSpec
import java.io.EOFException
import java.io.IOException
import java.io.InputStream
import java.io.InterruptedIOException
import java.net.HttpURLConnection
import java.net.URL
import java.util.Collections
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.atomic.AtomicLong

// AUDIO FROM ANOTHER SOURCE (donor): the donor's reads, as on Tizen's engine
// (one audio connection). ONE HTTP exchange at a time per loader, never the
// ParaleloDataSource lanes, no cache folder; each exchange is counted in
// MediaHttpBudget as a player exchange (owner "player-doador"): on debrid
// hosts it takes one of the player's 3 slots and the file keeps the rest.
// A connection nobody read for a while is released (Tizen's
// dts_engine_release) and the next read takes it again with one Range request.
// Messages never carry the URL: they reach C's log (event 3).
@androidx.annotation.OptIn(UnstableApi::class)
internal class DoadorHttp(
    private val ua: String?,
    private val props: Map<String, String>,
    private val dono: String,
    private val saude: DoadorSaude?,
) : BaseDataSource(true) {

    class Erro(msg: String) : IOException(msg)

    class Fabrica(private val ua: String?, private val props: Map<String, String>,
                  private val dono: String, private val saude: DoadorSaude?) : DataSource.Factory {
        override fun createDataSource(): DataSource = DoadorHttp(ua, props, dono, saude)
    }

    companion object {
        private const val TAG = "nuvio-doador"
        private const val PULO_SEM_RANGE_MAX = 16L shl 20

        /** "Name: value" lines of the add-on headers -> (User-Agent, the others). */
        fun cabecalhos(cab: String): Pair<String?, Map<String, String>> {
            var ua: String? = null
            val props = HashMap<String, String>()
            for (linha in cab.split('\n')) {
                val i = linha.indexOf(':')
                if (i <= 0) continue
                val nome = linha.substring(0, i).trim()
                val valor = linha.substring(i + 1).trim()
                if (nome.isEmpty()) continue
                if (nome.equals("User-Agent", ignoreCase = true)) ua = valor else props[nome] = valor
            }
            return ua to props
        }
    }

    private val trava = Any()
    private var spec: DataSpec? = null
    private var urlFinal: URL? = null
    private var con: HttpURLConnection? = null
    private var entrada: InputStream? = null
    private var pos = 0L                 // absolute byte offset of the next read
    private var restante = C.LENGTH_UNSET.toLong()
    private var aberto = false
    private var lendo = false
    private var ultimaLeitura = 0L
    @Volatile private var fechado = false

    private fun conferir() {
        if (fechado || Thread.currentThread().isInterrupted) throw InterruptedIOException("donor read canceled")
    }

    private fun desconectar(c: HttpURLConnection?) {
        if (c != null) MediaHttpBudget.close(c)
    }

    // Redirects followed by hand (https -> http as the add-ons do), each hop its own budget permit.
    private fun conectar(u0: URL, ini: Long, ultimo: Long): HttpURLConnection {
        var u = u0
        repeat(10) {
            conferir()
            val c = MediaHttpBudget.open(u, dono, { it.openConnection() as HttpURLConnection }, ::conferir)
            var proximo: URL? = null
            try {
                c.connectTimeout = 15000
                c.readTimeout = 20000
                c.instanceFollowRedirects = false
                if (ua != null) c.setRequestProperty("User-Agent", ua)
                for ((k, v) in props) c.setRequestProperty(k, v)
                c.setRequestProperty("Accept-Encoding", "identity")
                if (ini > 0 || ultimo >= 0) c.setRequestProperty("Range", if (ultimo >= 0) "bytes=$ini-$ultimo" else "bytes=$ini-")
                val code = try { c.responseCode } catch (e: IOException) {
                    if (!fechado) MediaHttpBudget.recusou(u, e)
                    throw e
                }
                MediaHttpBudget.atendeu(u)
                if (code in 300..399 && code != 304) {
                    val loc = c.getHeaderField("Location")
                    if (loc.isNullOrEmpty()) throw Erro("HTTP $code without Location")
                    proximo = URL(u, loc)
                } else if (code !in 200..299) {
                    throw Erro("HTTP $code")
                } else {
                    urlFinal = u
                    return c
                }
            } catch (e: Throwable) {
                desconectar(c)
                throw e
            }
            desconectar(c)
            u = proximo!!
        }
        throw Erro("too many redirects")
    }

    // 206, or 200 from a server that ignores Range: then the skipped head is read and dropped (small skips only).
    private fun abrirEm(u: URL, ini: Long, ultimo: Long): Long {
        val c = conectar(u, ini, ultimo)
        val code = c.responseCode
        var corpo: InputStream = c.inputStream
        var total = C.LENGTH_UNSET.toLong()
        if (code == 206) {
            val n = c.getHeaderField("Content-Length")?.toLongOrNull()
            if (n != null && n >= 0) total = n
        } else {
            val n = c.getHeaderField("Content-Length")?.toLongOrNull()
            if (ini > 0) {
                if (ini > PULO_SEM_RANGE_MAX) { desconectar(c); throw Erro("server ignores Range") }
                var falta = ini
                val lixo = ByteArray(64 * 1024)
                while (falta > 0) {
                    conferir()
                    val r = corpo.read(lixo, 0, minOf(lixo.size.toLong(), falta).toInt())
                    if (r < 0) { desconectar(c); throw EOFException() }
                    falta -= r
                }
            }
            if (n != null && n >= ini) total = n - ini
        }
        synchronized(trava) {
            if (fechado) { desconectar(c); throw InterruptedIOException("donor read canceled") }
            con = c; entrada = corpo; ultimaLeitura = SystemClock.elapsedRealtime()
        }
        return total
    }

    override fun open(dataSpec: DataSpec): Long {
        fechado = false
        transferInitializing(dataSpec)
        spec = dataSpec
        pos = dataSpec.position
        val u = URL(dataSpec.uri.toString())
        val ultimo = if (dataSpec.length != C.LENGTH_UNSET.toLong()) dataSpec.position + dataSpec.length - 1 else -1L
        // Each load (start, seek) is a new DataSource: the add-on's redirect is resolved once per session.
        val guardado = saude?.destino?.takeIf { it.first == u.toString() }?.second
        val total = if (guardado == null) abrirEm(u, pos, ultimo) else try { abrirEm(guardado, pos, ultimo) } catch (e: IOException) {
            if (fechado || e is InterruptedIOException) throw e
            Log.w(TAG, "[doador] android: resolved destination failed (${e.javaClass.simpleName}); asking the add-on again")
            abrirEm(u, pos, ultimo)
        }
        urlFinal?.let { if (it.toString() != u.toString()) saude?.destino = u.toString() to it }
        restante = if (dataSpec.length != C.LENGTH_UNSET.toLong()) dataSpec.length else total
        aberto = true
        saude?.registrar(this)
        transferStarted(dataSpec)
        return restante
    }

    override fun read(buffer: ByteArray, offset: Int, length: Int): Int {
        if (length == 0) return 0
        if (restante == 0L) return C.RESULT_END_OF_INPUT
        var ent: InputStream? = null
        synchronized(trava) {
            conferir()
            lendo = true
            ent = entrada
        }
        try {
            if (ent == null) {
                // Released while idle: one Range request from where the extractor stands.
                val s = spec ?: throw Erro("donor source not open")
                val ultimo = if (restante > 0) pos + restante - 1 else -1L
                abrirEm(urlFinal ?: URL(s.uri.toString()), pos, ultimo)
                ent = synchronized(trava) { entrada }
                Log.i(TAG, "[doador] android: connection taken again at byte $pos")
            }
            val max = if (restante > 0) minOf(length.toLong(), restante).toInt() else length
            val n = ent!!.read(buffer, offset, max)
            if (n < 0) {
                if (restante > 0) throw EOFException()
                return C.RESULT_END_OF_INPUT
            }
            pos += n
            if (restante > 0) restante -= n
            bytesTransferred(n)
            saude?.bytes(n)
            return n
        } finally {
            synchronized(trava) { lendo = false; ultimaLeitura = SystemClock.elapsedRealtime() }
        }
    }

    /** Health tick (main thread): drops the connection when no read came for [ms]. */
    fun soltarSeOciosa(ms: Long): Boolean {
        var c: HttpURLConnection? = null
        synchronized(trava) {
            if (lendo || fechado || con == null || SystemClock.elapsedRealtime() - ultimaLeitura < ms) return false
            c = con
            con = null
            entrada = null
        }
        desconectar(c)
        return true
    }

    override fun getUri(): Uri? = urlFinal?.let { Uri.parse(it.toString()) } ?: spec?.uri

    override fun getResponseHeaders(): Map<String, List<String>> = synchronized(trava) { con?.headerFields } ?: emptyMap()

    override fun close() {
        fechado = true
        var c: HttpURLConnection? = null
        synchronized(trava) { c = con; con = null; entrada = null }
        saude?.esquecer(this)
        try { desconectar(c) } finally {
            spec = null
            if (aberto) { aberto = false; transferEnded() }
        }
    }
}

/** Donor loader health for C (event 4) and the idle release, per donor session. */
internal class DoadorSaude {
    private val total = AtomicLong()
    @Volatile private var ultimoByte = 0L
    /** The add-on link and where it redirected to (asked once per session). */
    @Volatile var destino: Pair<String, URL>? = null
    private val fontes: MutableSet<DoadorHttp> = Collections.newSetFromMap(ConcurrentHashMap())
    private var totalAntes = 0L
    private var amostraEm = 0L

    fun bytes(n: Int) { total.addAndGet(n.toLong()); ultimoByte = SystemClock.elapsedRealtime() }
    fun registrar(d: DoadorHttp) { fontes.add(d) }
    fun esquecer(d: DoadorHttp) { fontes.remove(d) }

    /** (kB/s since the previous call, ms since the last byte; -1 before any byte). Main thread. */
    fun amostra(): Pair<Int, Long> {
        val agora = SystemClock.elapsedRealtime()
        val t = total.get()
        val kbs = if (amostraEm == 0L || agora <= amostraEm) 0
                  else ((t - totalAntes) * 1000L / (agora - amostraEm) / 1024L).coerceIn(0L, Int.MAX_VALUE.toLong()).toInt()
        totalAntes = t; amostraEm = agora
        val ub = ultimoByte
        return kbs to (if (ub == 0L) -1L else agora - ub)
    }

    fun soltarOciosas(ms: Long): Int = fontes.count { it.soltarSeOciosa(ms) }
}
