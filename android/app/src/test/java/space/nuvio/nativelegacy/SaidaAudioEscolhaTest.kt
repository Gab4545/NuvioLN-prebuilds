package space.nuvio.nativelegacy

import androidx.media3.common.C
import androidx.media3.common.MimeTypes
import org.junit.Assert.*
import org.junit.Test
import java.nio.ByteBuffer
import java.nio.ByteOrder
import space.nuvio.nativelegacy.SaidaAudioEscolha as E

// Ajustes > Saida de audio: the Auto resolver against several routes, the fixed
// choices, the sink's bitstream rule, AC3 frame counting and the 16-bit fallback.
@androidx.annotation.OptIn(androidx.media3.common.util.UnstableApi::class)
class SaidaAudioEscolhaTest {
    private val tvSpeakers = RotaAudio(emptySet(), 2)
    private val arcAc3 = RotaAudio(setOf(C.ENCODING_AC3), 2)
    private val soundbarDolby = RotaAudio(setOf(C.ENCODING_AC3, C.ENCODING_E_AC3, C.ENCODING_E_AC3_JOC), 2)
    private val receiverFull = RotaAudio(setOf(C.ENCODING_AC3, C.ENCODING_E_AC3, C.ENCODING_DTS, C.ENCODING_DTS_HD,
        C.ENCODING_DOLBY_TRUEHD), 8)
    private val hdmiPcm8 = RotaAudio(emptySet(), 8)
    private val dtsCoreOnly = RotaAudio(setOf(C.ENCODING_AC3, C.ENCODING_DTS), 8)

    private fun d(escolha: Int, mime: String, ch: Int, rota: RotaAudio, vel: Boolean = false, ffmpeg: Boolean = false) =
        E.decidir(escolha, mime, ch, rota, vel, ffmpeg)

    @Test fun autoPassesWhatTheRouteDeclares() {
        val a = d(E.AUTO, MimeTypes.AUDIO_DTS_HD, 8, receiverFull)
        assertEquals(E.CAMINHO_PASSTHROUGH, a.caminho); assertFalse(a.forcaFfmpeg)
        assertEquals(E.CAMINHO_PASSTHROUGH, d(E.AUTO, MimeTypes.AUDIO_TRUEHD, 8, receiverFull).caminho)
        assertEquals(E.CAMINHO_PASSTHROUGH, d(E.AUTO, MimeTypes.AUDIO_E_AC3_JOC, 6, soundbarDolby).caminho)
        // DTS-HD on a route with only the DTS core: Media3 passes the core.
        assertEquals(E.CAMINHO_PASSTHROUGH, d(E.AUTO, MimeTypes.AUDIO_DTS_HD, 8, dtsCoreOnly).caminho)
    }

    @Test fun autoConvertsToAc3WhenTheRouteTakesAc3() {
        val a = d(E.AUTO, MimeTypes.AUDIO_DTS_HD, 8, soundbarDolby)
        assertEquals(E.AC3, a.tipo); assertEquals(6, a.canais); assertEquals(640_000, a.bitrate)
        assertTrue(a.forcaFfmpeg); assertTrue(a.coreOnly); assertFalse(a.downmixDecoder)
        val t = d(E.AUTO, MimeTypes.AUDIO_TRUEHD, 8, arcAc3)
        assertEquals(E.AC3, t.tipo); assertTrue(t.downmixDecoder); assertFalse(t.coreOnly)
        // E-AC3 5.1 on an AC3-only ARC: re-encoded, so the receiver keeps the surround.
        assertEquals(E.AC3, d(E.AUTO, MimeTypes.AUDIO_E_AC3, 6, arcAc3).tipo)
    }

    @Test fun autoFallsBackToLpcmThenStereo() {
        val l = d(E.AUTO, MimeTypes.AUDIO_DTS, 6, hdmiPcm8)
        assertEquals(E.PCM16, l.tipo); assertEquals(6, l.canais); assertFalse(l.coreOnly); assertTrue(l.forcaFfmpeg)
        val s = d(E.AUTO, MimeTypes.AUDIO_DTS_HD, 8, tvSpeakers)
        assertEquals(E.PCM16, s.tipo); assertEquals(2, s.canais); assertTrue(s.coreOnly); assertTrue(s.forcaFfmpeg)
        val st = d(E.AUTO, MimeTypes.AUDIO_AAC, 2, tvSpeakers)
        assertEquals(2, st.canais); assertFalse(st.forcaFfmpeg)
    }

    @Test fun ffmpegNeverPassesThrough() {
        // A donor DTS on a full receiver: no bitstream copy in FFmpeg, so AC3 5.1.
        val a = d(E.AUTO, MimeTypes.AUDIO_DTS, 6, receiverFull, ffmpeg = true)
        assertEquals(E.AC3, a.tipo)
        assertEquals(E.CAMINHO_PCM, d(E.ORIGINAL, MimeTypes.AUDIO_DTS, 6, receiverFull, ffmpeg = true).caminho)
    }

    @Test fun speedNeedsIntegerPcm() {
        val a = d(E.AUTO, MimeTypes.AUDIO_DTS, 6, receiverFull, vel = true)
        assertEquals(E.PCM16, a.tipo); assertEquals(6, a.canais)
        assertEquals(E.PCM16, d(E.LPCM24, MimeTypes.AUDIO_TRUEHD, 8, hdmiPcm8, vel = true).tipo)
        assertEquals(E.PCM16, d(E.DD51, MimeTypes.AUDIO_DTS, 6, arcAc3, vel = true).tipo)
        assertFalse(E.aceitaBitstream(E.AUTO, C.ENCODING_AC3, receiverFull, true))
        assertFalse(E.floatPermitido(E.LPCM24, true))
    }

    @Test fun fixedChoices() {
        val o = d(E.ORIGINAL, MimeTypes.AUDIO_TRUEHD, 8, tvSpeakers)
        assertEquals(E.PCM16, o.tipo); assertEquals(8, o.canais); assertTrue(o.forcaFfmpeg)
        val l24 = d(E.LPCM24, MimeTypes.AUDIO_TRUEHD, 8, receiverFull)
        assertEquals(E.PCM_FLOAT, l24.tipo); assertEquals(8, l24.canais); assertTrue(l24.forcaFfmpeg); assertFalse(l24.downmixDecoder)
        assertEquals(E.PCM16, d(E.LPCM16, MimeTypes.AUDIO_DTS_HD, 8, receiverFull).tipo)
        val dd = d(E.DD51, MimeTypes.AUDIO_DTS_HD, 8, receiverFull)
        assertEquals(E.AC3, dd.tipo); assertEquals(6, dd.canais); assertTrue(dd.coreOnly)
        val ddp = d(E.DDP51, MimeTypes.AUDIO_TRUEHD, 8, soundbarDolby)
        assertEquals(E.E_AC3, ddp.tipo); assertEquals(1_024_000, ddp.bitrate); assertTrue(ddp.downmixDecoder)
        val dd20 = d(E.DD20, MimeTypes.AUDIO_DTS, 6, arcAc3)
        assertEquals(E.AC3, dd20.tipo); assertEquals(2, dd20.canais); assertEquals(192_000, dd20.bitrate)
        // The Dolby choices convert DTS and TrueHD only: an AC3 track passes as it is.
        assertEquals(E.CAMINHO_PASSTHROUGH, d(E.DD51, MimeTypes.AUDIO_AC3, 6, arcAc3).caminho)
        val st = d(E.ESTEREO, MimeTypes.AUDIO_DTS_HD, 8, receiverFull)
        assertEquals(2, st.canais); assertTrue(st.coreOnly); assertTrue(st.forcaFfmpeg)
        // Out of range reads as Auto.
        assertEquals(E.CAMINHO_PASSTHROUGH, d(42, MimeTypes.AUDIO_DTS, 6, receiverFull).caminho)
    }

    @Test fun dolbyAndDtsToPcmAlwaysDecodeInFfmpeg() {
        // SEI-120G: the box's OMX AC3 decoder gave static (LPCM 16, Stereo) and crashed (LPCM 24).
        for (c in intArrayOf(E.LPCM24, E.LPCM16, E.ESTEREO)) {
            val a = d(c, MimeTypes.AUDIO_AC3, 6, receiverFull)
            assertEquals(E.CAMINHO_PCM, a.caminho); assertTrue(a.forcaFfmpeg)
            assertTrue(d(c, MimeTypes.AUDIO_E_AC3, 6, receiverFull).forcaFfmpeg)
        }
        assertEquals(2, d(E.ESTEREO, MimeTypes.AUDIO_AC3, 6, receiverFull).canais)
        // Auto and Original falling back to PCM on a PCM-only route.
        assertTrue(d(E.AUTO, MimeTypes.AUDIO_AC3, 6, tvSpeakers).forcaFfmpeg)
        assertTrue(d(E.ORIGINAL, MimeTypes.AUDIO_AC3, 6, hdmiPcm8).forcaFfmpeg)
        // Bitstream stays on the platform renderer; PCM-only codecs keep the platform decoder.
        val p = d(E.ORIGINAL, MimeTypes.AUDIO_AC3, 6, arcAc3)
        assertEquals(E.CAMINHO_PASSTHROUGH, p.caminho); assertFalse(p.forcaFfmpeg)
        assertFalse(d(E.LPCM16, MimeTypes.AUDIO_AAC, 6, receiverFull).forcaFfmpeg)
        assertFalse(d(E.ESTEREO, MimeTypes.AUDIO_OPUS, 6, receiverFull).forcaFfmpeg)
    }

    @Test fun sinkBitstreamRule() {
        assertTrue(E.aceitaBitstream(E.AUTO, C.ENCODING_DTS, receiverFull, false))
        assertTrue(E.aceitaBitstream(E.DD51, C.ENCODING_AC3, receiverFull, false))
        assertFalse(E.aceitaBitstream(E.DD51, C.ENCODING_DTS, receiverFull, false))
        assertTrue(E.aceitaBitstream(E.DDP51, C.ENCODING_E_AC3, receiverFull, false))
        assertFalse(E.aceitaBitstream(E.LPCM16, C.ENCODING_AC3, receiverFull, false))
        assertFalse(E.aceitaBitstream(E.ESTEREO, C.ENCODING_AC3, receiverFull, false))
        assertFalse(E.aceitaBitstream(E.AUTO, C.ENCODING_E_AC3, arcAc3, false))
    }

    @Test fun tunnelingAndFloat() {
        assertTrue(E.tunelPermitido(E.ORIGINAL, tvSpeakers))
        assertTrue(E.tunelPermitido(E.AUTO, receiverFull))
        assertFalse(E.tunelPermitido(E.AUTO, soundbarDolby))
        assertFalse(E.tunelPermitido(E.LPCM24, receiverFull))
        assertFalse(E.tunelPermitido(E.DD51, receiverFull))
        assertTrue(E.floatPermitido(E.LPCM24, false)); assertFalse(E.floatPermitido(E.LPCM16, false))
    }

    @Test fun logLine() {
        val dec = d(E.AUTO, MimeTypes.AUDIO_DTS_HD, 8, soundbarDolby)
        val l = E.linha(E.AUTO, MimeTypes.AUDIO_DTS_HD, 8, soundbarDolby, dec, doador = false)
        assertTrue(l, l.startsWith("[audio-out] route=ac3+eac3"))
        assertTrue(l, l.contains("choice=0 source=audio/vnd.dts.hd 8ch -> ac3 6ch enc=ac3 640k"))
        assertTrue(l, l.contains("core-only=yes downmix-in-decoder=no"))
    }

    // AC3 syncframe: 0B77, crc, fscod|frmsizecod, bsid=8.
    private fun ac3(fscod: Int, code: Int): ByteArray {
        val size = Ac3Quadros.tamanho(ByteBuffer.wrap(byteArrayOf(0x0B, 0x77, 0, 0, ((fscod shl 6) or code).toByte(), 0x40)), 0)
        val b = ByteArray(size); b[0] = 0x0B; b[1] = 0x77; b[4] = ((fscod shl 6) or code).toByte(); b[5] = 0x40
        return b
    }

    // E-AC3 syncframe: strmtyp (0 independent, 1 dependent), frmsiz, bsid=16.
    private fun eac3(strmtyp: Int, bytes: Int): ByteArray {
        val words = bytes / 2 - 1
        val b = ByteArray(bytes); b[0] = 0x0B; b[1] = 0x77
        b[2] = ((strmtyp shl 6) or (words shr 8)).toByte(); b[3] = words.toByte(); b[5] = (16 shl 3).toByte()
        return b
    }

    @Test fun ac3FrameSizesAndCount() {
        assertEquals(2560, ac3(0, 36).size)          // 640 kb/s at 48 kHz
        assertEquals(768, ac3(0, 20).size)           // 192 kb/s at 48 kHz
        assertEquals(2786, ac3(1, 36).size)          // 640 kb/s at 44.1 kHz, 1393 words
        assertEquals(2788, ac3(1, 37).size)          // the padded one, 1394 words
        assertEquals(3840, ac3(2, 36).size)          // 32 kHz
        val three = ac3(0, 36) + ac3(0, 36) + ac3(0, 36)
        assertEquals(3, Ac3Quadros.contar(ByteBuffer.wrap(three)))
        assertEquals(1, Ac3Quadros.contar(ByteBuffer.wrap(ByteArray(10))))
        // Independent + dependent substream = one access unit.
        val eac = eac3(0, 2048) + eac3(1, 512) + eac3(0, 2048) + eac3(1, 512)
        assertEquals(2, Ac3Quadros.contar(ByteBuffer.wrap(eac)))
    }

    @Test fun highResolutionPcmTo16Bits() {
        val f = ByteBuffer.allocate(12).order(ByteOrder.nativeOrder())
        f.putFloat(1f); f.putFloat(-1f); f.putFloat(0.5f); f.flip()
        val s = Pcm16.converter(f, C.ENCODING_PCM_FLOAT)
        assertEquals(0, f.position())   // the input stays for the caller
        assertEquals(32767, s.short.toInt()); assertEquals(-32767, s.short.toInt()); assertEquals(16384, s.short.toInt())
        // 24-bit LE 0x123456 -> 0x1234; -1 (FFFFFF) -> -1.
        val p24 = ByteBuffer.wrap(byteArrayOf(0x56, 0x34, 0x12, -1, -1, -1))
        val s24 = Pcm16.converter(p24, C.ENCODING_PCM_24BIT)
        assertEquals(0x1234, s24.short.toInt()); assertEquals(-1, s24.short.toInt())
        val p32 = ByteBuffer.wrap(byteArrayOf(0, 0, 0x00, -128))
        assertEquals(-32768, Pcm16.converter(p32, C.ENCODING_PCM_32BIT).short.toInt())
        assertTrue(Pcm16.altaResolucao(C.ENCODING_PCM_24BIT)); assertFalse(Pcm16.altaResolucao(C.ENCODING_PCM_16BIT))
    }

    @Test fun floatStageGainDownmixAnd24BitInput() {
        // 6 channels of float at 0.25, gain 2 (linear below the knee), no downmix.
        val f = ByteBuffer.allocate(6 * 4).order(ByteOrder.nativeOrder())
        repeat(6) { f.putFloat(0.25f) }; f.flip()
        val g = PcmFloat.processar(f, C.ENCODING_PCM_FLOAT, 6, null, 2f).order(ByteOrder.nativeOrder())
        assertEquals(24, g.remaining()); assertEquals(0.5f, g.getFloat(0), 1e-6f)
        // 5.1 to stereo: L = (FL + c*C + c*SL) scaled; full-scale input never clips.
        val m = StereoDownmixMatrix.coefficients(6)
        val full = ByteBuffer.allocate(6 * 4).order(ByteOrder.nativeOrder())
        repeat(6) { full.putFloat(1f) }; full.flip()
        val s = PcmFloat.processar(full, C.ENCODING_PCM_FLOAT, 6, m, 1f).order(ByteOrder.nativeOrder())
        assertEquals(8, s.remaining())
        assertTrue(s.getFloat(0) <= 1f + 1e-6f); assertTrue(s.getFloat(0) > 0.9f)
        // 24-bit LE: 0x400000 = 0.5, two channels.
        val p24 = ByteBuffer.wrap(byteArrayOf(0, 0, 0x40, 0, 0, -64))
        val q = PcmFloat.processar(p24, C.ENCODING_PCM_24BIT, 2, null, 1f).order(ByteOrder.nativeOrder())
        assertEquals(0.5f, q.getFloat(0), 1e-6f); assertEquals(-0.5f, q.getFloat(4), 1e-6f)
        assertEquals(0, p24.position())
    }
}
