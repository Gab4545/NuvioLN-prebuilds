package space.nuvio.nativelegacy

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class DoadorMapaTest {
    private fun mapa(k: Double = 1.0, desloc: Double = 0.0, vararg t: DoubleArray, arq: Int = -1): DoaMapa =
        DoaMapa.criar(k, desloc, DoubleArray(t.size) { t[it][0] }, DoubleArray(t.size) { t[it][1] },
            DoubleArray(t.size) { t[it][2] }, IntArray(t.size) { t[it][3].toInt() }, arq)

    private fun tr(ini: Double, fim: Double, desl: Double, origem: Int) = doubleArrayOf(ini, fim, desl, origem.toDouble())

    @Test fun offsetOnlyBothWays() {
        val m = mapa(desloc = 1.5)
        assertEquals(1, m.n)
        assertEquals(11_500_000L, m.arquivoUs(10_000_000L, 0))
        assertEquals(10_000_000L, m.doadorUs(11_500_000L, 0))
        // Negative offset: the donor runs ahead of the file.
        val neg = mapa(desloc = -2.25)
        assertEquals(7_750_000L, neg.arquivoUs(10_000_000L, 0))
        assertEquals(12_250_000L, neg.doadorUs(10_000_000L, 0))
    }

    @Test fun palRatioBothWays() {
        val k = 25.0 / 23.976
        val m = mapa(k = k, desloc = 0.4)
        val td = 3_600_000_000L
        val t = m.arquivoUs(td, 0)
        assertEquals(Math.round(k * td) + 400_000L, t)
        assertEquals(td, m.doadorUs(t, 0))
        // Round trip stays within a microsecond across the film.
        for (s in longArrayOf(0L, 1_000_000L, 7_200_000_000L)) {
            val ida = m.doadorUs(m.arquivoUs(s, 0), 0)
            assertTrue("roundtrip $s -> $ida", kotlin.math.abs(ida - s) <= 1)
        }
    }

    @Test fun invalidRatioFallsBackToOne() {
        assertEquals(1.0, mapa(k = 0.0).k, 0.0)
        assertEquals(1.0, mapa(k = Double.NaN).k, 0.0)
    }

    @Test fun stretchLookupAndNormalization() {
        // First stretch covers anything before; a hole and a finite tail become silence.
        val m = mapa(1.0, 0.0,
            tr(0.0, 100.0, 1.0, 0),
            tr(120.0, 200.0, -3.0, 0),
            tr(200.0, 300.0, 0.0, 1))
        assertEquals(5, m.n)
        assertEquals(0, m.trecho(-5_000_000L))
        assertEquals(0, m.trecho(99_999_999L))
        assertEquals(1, m.trecho(100_000_000L))
        assertEquals(DoaMapa.SILENCIO, m.origem[1])
        assertEquals(2, m.trecho(120_000_000L))
        assertEquals(3, m.trecho(250_000_000L))
        assertEquals(DoaMapa.ARQUIVO, m.origem[3])
        assertEquals(4, m.trecho(400_000_000L))
        assertEquals(DoaMapa.SILENCIO, m.origem[4])
        assertEquals(DoaMapa.FIM, m.fimUs[4])
        assertTrue(m.segue())
    }

    @Test fun overlapsAreCutAndOrderIsFixed() {
        val m = mapa(1.0, 0.0,
            tr(50.0, 0.0, 2.0, 0),
            tr(0.0, 60.0, 1.0, 0))
        assertEquals(2, m.n)
        assertEquals(60_000_000L, m.iniUs[1])
        assertEquals(2_000_000L, m.deslUs[1])
        assertEquals(DoaMapa.FIM, m.fimUs[1])
    }

    @Test fun multipleStretchesMapEachWithItsOffset() {
        val m = mapa(1.0, 0.0,
            tr(0.0, 600.0, 0.5, 0),
            tr(600.0, 0.0, 10.5, 0))
        assertEquals(100_500_000L, m.arquivoUs(100_000_000L, 0))
        assertEquals(610_500_000L, m.arquivoUs(600_000_000L, 1))
        assertEquals(590_000_000L, m.doadorUs(600_500_000L, 1))
        // Ending stretch 0 the donor is at 599.5 s; stretch 1 starts reading it at 589.5 s: back 10 s.
        assertEquals(-10_000_000L, m.saltoUs(0, 1))
    }

    @Test fun continuousStretchesNeedNoJump() {
        val m = mapa(1.0, 0.0,
            tr(0.0, 600.0, 0.5, 0),
            tr(600.0, 0.0, 0.52, 0))
        assertEquals(0L, m.saltoUs(0, 1))   // 20 ms: continuous
        val adiante = mapa(1.0, 0.0,
            tr(0.0, 600.0, 0.5, 0),
            tr(600.0, 0.0, -4.5, 0))
        assertEquals(5_000_000L, adiante.saltoUs(0, 1))
    }

    @Test fun classifyAtStretchBoundaries() {
        val m = mapa(1.0, 0.0,
            tr(0.0, 10.0, 0.0, 0),
            tr(10.0, 20.0, 0.0, 1),
            tr(20.0, 0.0, 0.0, 0))
        assertEquals(DoaMapa.EMITIR, m.classificar(9_999_999L, 0))
        assertEquals(DoaMapa.DEPOIS, m.classificar(10_000_000L, 0))
        assertEquals(DoaMapa.ANTES, m.classificar(9_999_999L, 1))
        assertEquals(DoaMapa.EMITIR, m.classificar(10_000_000L, 1))
        assertEquals(DoaMapa.DEPOIS, m.classificar(20_000_000L, 1))
        assertEquals(DoaMapa.EMITIR, m.classificar(Long.MAX_VALUE - 1, 2))
    }

    @Test fun followSwitchesOriginsAndBack() {
        val m = mapa(1.0, 0.0,
            tr(0.0, 10.0, 1.0, 0),
            tr(10.0, 20.0, 0.0, 1),
            tr(20.0, 30.0, 2.0, 2),
            tr(30.0, 0.0, -1.0, 0), arq = 3)
        assertEquals(3, m.arqId)
        assertEquals(0, m.proximoDoador(0))
        assertEquals(3, m.proximoDoador(1))
        assertEquals(3, m.proximoDoador(2))
        assertEquals(-1, mapa(1.0, 0.0, tr(0.0, 0.0, 0.0, 1)).proximoDoador(0))
        // Leaving the donor at 10 s (donor 9 s) for the file, back on the donor at 30 s (donor 31 s).
        assertEquals(22_000_000L, m.saltoUs(0, 3))
        assertFalse(mapa(desloc = 1.0).segue())
    }

    @Test fun seekTargetInEachStretch() {
        val k = 25.0 / 23.976
        val m = mapa(k, 0.0,
            tr(0.0, 100.0, 1.0, 0),
            tr(100.0, 200.0, 0.0, 1),
            tr(200.0, 300.0, 0.0, 2),
            tr(300.0, 0.0, 5.0, 0))
        // Inside a donor stretch: (t - desloc) / k.
        val b0 = m.busca(50_000_000L)
        assertEquals(0, b0.trecho); assertEquals(0, b0.doador)
        assertEquals(Math.round((50_000_000L - 1_000_000L) / k), b0.doadorUs)
        // Before the film start: clamped to the donor's 0.
        assertEquals(0L, m.busca(500_000L).doadorUs)
        // Follow stretch: the donor waits at the next donor stretch's start.
        val b1 = m.busca(150_000_000L)
        assertEquals(1, b1.trecho); assertEquals(3, b1.doador)
        assertEquals(Math.round((300_000_000L - 5_000_000L) / k), b1.doadorUs)
        // Silence: same.
        val b2 = m.busca(250_000_000L)
        assertEquals(2, b2.trecho); assertEquals(3, b2.doador); assertEquals(b1.doadorUs, b2.doadorUs)
        // Last stretch.
        val b3 = m.busca(400_000_000L)
        assertEquals(3, b3.trecho)
        assertEquals(Math.round((400_000_000L - 5_000_000L) / k), b3.doadorUs)
        // No donor audio after t.
        val semDoador = mapa(1.0, 0.0, tr(0.0, 10.0, 0.0, 0), tr(10.0, 0.0, 0.0, 1))
        assertEquals(-1L, semDoador.busca(20_000_000L).doadorUs)
        assertEquals(-1, semDoador.busca(20_000_000L).doador)
    }

    @Test fun defaultIsIdentity() {
        val m = DoaMapa.PADRAO
        assertEquals(1, m.n)
        assertEquals(123_456L, m.arquivoUs(123_456L, 0))
        assertEquals(0, m.trecho(Long.MIN_VALUE))
        assertEquals(0, m.trecho(Long.MAX_VALUE))
    }
}
