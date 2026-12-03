package space.nuvio.nativelegacy

import androidx.media3.common.C
import androidx.media3.common.MimeTypes
import androidx.media3.common.util.UnstableApi
import java.nio.ByteBuffer
import java.nio.ByteOrder

// AJUSTES > SAIDA DE AUDIO no Android (nativeSaidaAudio, src/ajustes.c): o que
// cada faixa vira. Logica pura (sem Android), testada em SaidaAudioEscolhaTest;
// NvPlayer liga isto aos renderers (MediaCodec recusa o que o FFmpeg tem de
// converter), ao FfmpegAudioRenderer (OutputPolicy) e ao SaidaAudioSink.

/** What the output route takes: encodings for passthrough and the PCM channel limit. */
data class RotaAudio(val encodings: Set<Int>, val maxCanais: Int) {
    fun aceita(encoding: Int) = encoding in encodings
    /** Passthrough as Media3 does it: DTS-HD falls back to its DTS core, E-AC3 JOC to E-AC3. */
    fun passa(encoding: Int) = aceita(encoding) ||
        (encoding == C.ENCODING_DTS_HD && aceita(C.ENCODING_DTS)) ||
        (encoding == C.ENCODING_E_AC3_JOC && aceita(C.ENCODING_E_AC3))
    override fun toString(): String {
        val nomes = encodings.sorted().joinToString("+") { SaidaAudioEscolha.nomeEncoding(it) }
        return "${if (nomes.isEmpty()) "pcm" else nomes}/${maxCanais}ch"
    }
    companion object {
        val SO_PCM = RotaAudio(emptySet(), 2)
    }
}

/**
 * One track's output. [caminho] PASSTHROUGH (the platform renderer sends the bitstream),
 * PCM (decoded, by MediaCodec or FFmpeg) or ENCODE (FFmpeg re-encodes to AC3/E-AC3).
 * [forcaFfmpeg]: the platform renderer must refuse the track so FFmpeg converts it.
 */
data class DecisaoAudio(
    val caminho: Int,
    val tipo: Int,            // SaidaAudioEscolha.PCM16 / PCM_FLOAT / AC3 / E_AC3 / BITSTREAM
    val canais: Int,          // output channels (0 = the source's)
    val bitrate: Int,         // encoded output, b/s
    val coreOnly: Boolean,    // DTS: decode the core only (lossy or narrower output)
    val downmixDecoder: Boolean, // TrueHD/MLP: the decoder mixes down to [canais]
    val forcaFfmpeg: Boolean,
) {
    fun descricao(): String = when (tipo) {
        SaidaAudioEscolha.BITSTREAM -> "passthrough"
        SaidaAudioEscolha.AC3 -> "ac3 ${canais}ch"
        SaidaAudioEscolha.E_AC3 -> "eac3 ${canais}ch"
        SaidaAudioEscolha.PCM_FLOAT -> "lpcm24 ${if (canais > 0) "${canais}ch" else "source"}"
        else -> "pcm16 ${if (canais > 0) "${canais}ch" else "source"}"
    }
    fun enc(): String = when (tipo) {
        SaidaAudioEscolha.AC3 -> "ac3 ${bitrate / 1000}k"
        SaidaAudioEscolha.E_AC3 -> "eac3 ${bitrate / 1000}k"
        SaidaAudioEscolha.BITSTREAM -> "source"
        else -> "none"
    }
}

@androidx.annotation.OptIn(UnstableApi::class)
object SaidaAudioEscolha {
    // nativeSaidaAudio (V_DTS_SAIDA do Android).
    const val AUTO = 0
    const val ORIGINAL = 1
    const val LPCM24 = 2
    const val LPCM16 = 3
    const val DD51 = 4
    const val DDP51 = 5
    const val DD20 = 6
    const val ESTEREO = 7

    const val CAMINHO_PASSTHROUGH = 0
    const val CAMINHO_PCM = 1
    const val CAMINHO_ENCODE = 2

    const val PCM16 = 0
    const val PCM_FLOAT = 1
    const val AC3 = 2
    const val E_AC3 = 3
    const val BITSTREAM = 4

    const val AC3_51_BPS = 640_000
    const val AC3_20_BPS = 192_000
    const val EAC3_51_BPS = 1_024_000
    const val EAC3_20_BPS = 256_000
    private const val MAX_PCM = 8

    fun valida(escolha: Int) = if (escolha in AUTO..ESTEREO) escolha else AUTO

    /** The bitstream encoding of [mime], or null (PCM-only codecs: AAC, FLAC, Opus...). */
    fun encodingDe(mime: String?): Int? = when (mime) {
        MimeTypes.AUDIO_AC3 -> C.ENCODING_AC3
        MimeTypes.AUDIO_E_AC3 -> C.ENCODING_E_AC3
        MimeTypes.AUDIO_E_AC3_JOC -> C.ENCODING_E_AC3_JOC
        MimeTypes.AUDIO_DTS -> C.ENCODING_DTS
        MimeTypes.AUDIO_DTS_HD -> C.ENCODING_DTS_HD
        MimeTypes.AUDIO_TRUEHD -> C.ENCODING_DOLBY_TRUEHD
        else -> null
    }

    fun ehDts(mime: String?) = mime == MimeTypes.AUDIO_DTS || mime == MimeTypes.AUDIO_DTS_HD
    fun ehTrueHd(mime: String?) = mime == MimeTypes.AUDIO_TRUEHD
    /** What the DD/DD+/2.0 choices (and the forced FFmpeg path) convert: DTS and TrueHD. */
    fun converte(mime: String?) = ehDts(mime) || ehTrueHd(mime)

    fun nomeEncoding(e: Int): String = when (e) {
        C.ENCODING_AC3 -> "ac3"
        C.ENCODING_E_AC3 -> "eac3"
        C.ENCODING_E_AC3_JOC -> "eac3joc"
        C.ENCODING_DTS -> "dts"
        C.ENCODING_DTS_HD -> "dtshd"
        C.ENCODING_DOLBY_TRUEHD -> "truehd"
        else -> "enc$e"
    }

    /**
     * The decision for a track of [mime] with [canaisFonte] channels (<= 0: unknown). [ffmpeg]:
     * decoded by FFmpeg, which cannot pass a bitstream through (donor tracks, or the platform
     * renderer could not take it): the rules then skip passthrough. [velocidadePcm]: speed != 1,
     * the sink needs 16-bit PCM (Sonic), so neither bitstream nor float.
     */
    fun decidir(escolha: Int, mime: String?, canaisFonte: Int, rota: RotaAudio,
                velocidadePcm: Boolean, ffmpeg: Boolean): DecisaoAudio {
        val ch = if (canaisFonte > 0) canaisFonte else if (converte(mime)) 6 else 2
        val pcmCh = minOf(ch, MAX_PCM)
        val enc = encodingDe(mime)
        val passa = !ffmpeg && !velocidadePcm && enc != null && rota.passa(enc)
        val conv = converte(mime)
        // PCM from a Dolby/DTS track: FFmpeg decodes it, never the box's own decoder
        // (NuvioTV's "prefer app decoders"). Amlogic's OMX AC3 decoder gives static or
        // crashes in MediaCodec_loop (SEI-120G); AAC/FLAC/Opus keep the platform decoder.
        val decodeFfmpeg = enc != null
        fun pcm(canais: Int, float: Boolean = false): DecisaoAudio {
            val saida = minOf(canais, pcmCh)
            val estreita = saida < ch
            return DecisaoAudio(CAMINHO_PCM, if (float) PCM_FLOAT else PCM16, saida, 0,
                coreOnly = ehDts(mime) && estreita, downmixDecoder = ehTrueHd(mime) && estreita,
                forcaFfmpeg = decodeFfmpeg)
        }
        fun encode(tipo: Int, canais: Int, bps: Int) = DecisaoAudio(CAMINHO_ENCODE, tipo, canais, bps,
            coreOnly = ehDts(mime), downmixDecoder = ehTrueHd(mime) && canais < ch, forcaFfmpeg = true)
        val bitstream = DecisaoAudio(CAMINHO_PASSTHROUGH, BITSTREAM, 0, 0, coreOnly = false,
            downmixDecoder = false, forcaFfmpeg = false)
        return when (valida(escolha)) {
            AUTO -> when {
                passa -> bitstream
                ch > 2 && !velocidadePcm && rota.aceita(C.ENCODING_AC3) -> encode(AC3, 6, AC3_51_BPS)
                ch > 2 && rota.maxCanais >= pcmCh -> pcm(pcmCh)
                ch > 2 -> pcm(2)
                else -> pcm(pcmCh)
            }
            ORIGINAL -> if (passa) bitstream else pcm(pcmCh)
            LPCM24 -> pcm(pcmCh, float = !velocidadePcm)
            LPCM16 -> pcm(pcmCh)
            DD51, DDP51, DD20 -> when {
                !conv -> if (passa) bitstream else pcm(pcmCh)
                velocidadePcm -> pcm(if (escolha == DD20) 2 else pcmCh)
                escolha == DD20 -> encode(AC3, 2, AC3_20_BPS)
                escolha == DDP51 -> if (ch > 2) encode(E_AC3, 6, EAC3_51_BPS) else encode(E_AC3, 2, EAC3_20_BPS)
                else -> if (ch > 2) encode(AC3, 6, AC3_51_BPS) else encode(AC3, 2, AC3_20_BPS)
            }
            else -> pcm(2) // ESTEREO
        }
    }

    /**
     * Whether the sink takes a bitstream of [encoding] under [escolha]: the platform renderer's
     * passthrough where the choice keeps the source, and FFmpeg's AC3/E-AC3 output.
     */
    fun aceitaBitstream(escolha: Int, encoding: Int, rota: RotaAudio, velocidadePcm: Boolean): Boolean {
        if (velocidadePcm || !rota.passa(encoding)) return false
        val dtsOuThd = encoding == C.ENCODING_DTS || encoding == C.ENCODING_DTS_HD || encoding == C.ENCODING_DOLBY_TRUEHD
        return when (valida(escolha)) {
            AUTO, ORIGINAL -> true
            DD51, DDP51, DD20 -> !dtsOuThd
            else -> false // LPCM 24/16, Stereo
        }
    }

    /** Float PCM reaches the sink only for LPCM 24 at normal speed. */
    fun floatPermitido(escolha: Int, velocidadePcm: Boolean) = valida(escolha) == LPCM24 && !velocidadePcm

    /**
     * Tunneling (decided when the player is built): the source as it is (Original, LPCM 16) or
     * Auto on a route that passes every bitstream it would otherwise convert. Off for Stereo,
     * LPCM 24 (float) and the Dolby conversions.
     */
    fun tunelPermitido(escolha: Int, rota: RotaAudio): Boolean = when (valida(escolha)) {
        ORIGINAL, LPCM16 -> true
        AUTO -> rota.aceita(C.ENCODING_DTS) && rota.aceita(C.ENCODING_DOLBY_TRUEHD)
        else -> false
    }

    /** The per-track log line (CONTRACT: "[audio-out] route=... choice=... source=... -> ..."). */
    fun linha(escolha: Int, mime: String?, canais: Int, rota: RotaAudio, d: DecisaoAudio, doador: Boolean): String =
        "[audio-out] route=$rota choice=${valida(escolha)} source=$mime ${canais}ch${if (doador) " donor" else ""} -> " +
            "${d.descricao()} enc=${d.enc()} ffmpeg=${if (d.forcaFfmpeg || doador) "forced" else "if-needed"} " +
            "core-only=${if (d.coreOnly) "yes" else "no"} downmix-in-decoder=${if (d.downmixDecoder) "yes" else "no"}"
}

/** AC3/E-AC3 syncframes in a buffer: the sink counts one access unit per syncframe. */
object Ac3Quadros {
    private val KBPS = intArrayOf(32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 448, 512, 576, 640)

    /** Bytes of the syncframe at [p], or -1 when [p] does not start a valid one. */
    fun tamanho(b: ByteBuffer, p: Int): Int {
        if (b.limit() - p < 6) return -1
        if ((b.get(p).toInt() and 0xFF) != 0x0B || (b.get(p + 1).toInt() and 0xFF) != 0x77) return -1
        val bsid = (b.get(p + 5).toInt() and 0xF8) shr 3
        if (bsid > 10) {
            val frmsiz = ((b.get(p + 2).toInt() and 0x07) shl 8) or (b.get(p + 3).toInt() and 0xFF)
            return (frmsiz + 1) * 2
        }
        val fscod = (b.get(p + 4).toInt() and 0xC0) shr 6
        val code = b.get(p + 4).toInt() and 0x3F
        if (fscod == 3 || code / 2 >= KBPS.size) return -1
        val kbps = KBPS[code / 2]
        val palavras = when (fscod) {
            0 -> 2 * kbps
            1 -> kbps * 320 / 147 + (code and 1)
            else -> 3 * kbps
        }
        return palavras * 2
    }

    /** Syncframes from position to limit; at least 1 (an unparsable buffer counts as one). */
    fun contar(b: ByteBuffer): Int {
        var p = b.position()
        var n = 0
        while (p < b.limit()) {
            val t = tamanho(b, p)
            if (t <= 0) break
            // An E-AC3 dependent substream belongs to the access unit before it.
            val eac3 = ((b.get(p + 5).toInt() and 0xF8) shr 3) > 10
            if (!eac3 || ((b.get(p + 2).toInt() and 0xC0) shr 6) != 1) n++
            p += t
        }
        return maxOf(n, 1)
    }
}

/** High-resolution PCM to 16-bit, for the sink when float is not allowed (speed != 1). */
object Pcm16 {
    fun altaResolucao(encoding: Int) = encoding == C.ENCODING_PCM_24BIT || encoding == C.ENCODING_PCM_32BIT ||
        encoding == C.ENCODING_PCM_FLOAT || encoding == C.ENCODING_PCM_24BIT_BIG_ENDIAN ||
        encoding == C.ENCODING_PCM_32BIT_BIG_ENDIAN

    private fun bytesPorAmostra(encoding: Int) = when (encoding) {
        C.ENCODING_PCM_24BIT, C.ENCODING_PCM_24BIT_BIG_ENDIAN -> 3
        else -> 4
    }

    /** Converts [entrada] (position..limit, untouched) into a new native-order 16-bit buffer. */
    fun converter(entrada: ByteBuffer, encoding: Int): ByteBuffer {
        val n = (entrada.limit() - entrada.position()) / bytesPorAmostra(encoding)
        val saida = ByteBuffer.allocateDirect(n * 2).order(ByteOrder.nativeOrder())
        var p = entrada.position()
        when (encoding) {
            C.ENCODING_PCM_FLOAT -> {
                val f = entrada.duplicate().order(ByteOrder.nativeOrder())
                repeat(n) {
                    val v = (f.getFloat(p) * 32767f).coerceIn(-32768f, 32767f)
                    saida.putShort(Math.round(v).toShort()); p += 4
                }
            }
            C.ENCODING_PCM_24BIT -> repeat(n) {
                saida.putShort(((entrada.get(p + 2).toInt() shl 8) or (entrada.get(p + 1).toInt() and 0xFF)).toShort()); p += 3
            }
            C.ENCODING_PCM_32BIT -> repeat(n) {
                saida.putShort(((entrada.get(p + 3).toInt() shl 8) or (entrada.get(p + 2).toInt() and 0xFF)).toShort()); p += 4
            }
            C.ENCODING_PCM_24BIT_BIG_ENDIAN -> repeat(n) {
                saida.putShort(((entrada.get(p).toInt() shl 8) or (entrada.get(p + 1).toInt() and 0xFF)).toShort()); p += 3
            }
            else -> repeat(n) { // 32-bit big endian
                saida.putShort(((entrada.get(p).toInt() shl 8) or (entrada.get(p + 1).toInt() and 0xFF)).toShort()); p += 4
            }
        }
        saida.flip()
        return saida
    }
}

/**
 * LPCM 24 (float to the AudioTrack): DefaultAudioSink skips its audio processors on the float
 * path, so the F07 gain (GanhoMath) and the stereo downmix (StereoDownmixMatrix) are applied
 * here, in float. 24/32-bit integer input becomes float on the way.
 */
object PcmFloat {
    private fun amostra(b: ByteBuffer, p: Int, encoding: Int): Float = when (encoding) {
        C.ENCODING_PCM_FLOAT -> b.getFloat(p)
        C.ENCODING_PCM_24BIT -> ((b.get(p + 2).toInt() shl 16) or ((b.get(p + 1).toInt() and 0xFF) shl 8) or
            (b.get(p).toInt() and 0xFF)) / 8388608f
        C.ENCODING_PCM_32BIT -> b.getInt(p) / 2147483648f
        C.ENCODING_PCM_24BIT_BIG_ENDIAN -> ((b.get(p).toInt() shl 16) or ((b.get(p + 1).toInt() and 0xFF) shl 8) or
            (b.get(p + 2).toInt() and 0xFF)) / 8388608f
        else -> b.duplicate().order(ByteOrder.BIG_ENDIAN).getInt(p) / 2147483648f // 32-bit big endian
    }

    private fun bytes(encoding: Int) =
        if (encoding == C.ENCODING_PCM_24BIT || encoding == C.ENCODING_PCM_24BIT_BIG_ENDIAN) 3 else 4

    /**
     * [entrada] (position..limit, untouched) with [canais] channels -> native-order float with
     * [matriz]'s 2 channels (StereoDownmixMatrix layout) or the same channels, times [ganho].
     */
    fun processar(entrada: ByteBuffer, encoding: Int, canais: Int, matriz: FloatArray?, ganho: Float): ByteBuffer {
        val origem = entrada.duplicate().order(ByteOrder.nativeOrder())
        val passo = bytes(encoding)
        val quadros = (entrada.limit() - entrada.position()) / (passo * canais)
        val saiCanais = if (matriz != null) 2 else canais
        val saida = ByteBuffer.allocateDirect(quadros * saiCanais * 4).order(ByteOrder.nativeOrder())
        var p = entrada.position()
        val quadro = FloatArray(canais)
        repeat(quadros) {
            for (c in 0 until canais) { quadro[c] = amostra(origem, p, encoding); p += passo }
            if (matriz != null) {
                var l = 0f; var r = 0f
                for (c in 0 until canais) { l += quadro[c] * matriz[c * 2]; r += quadro[c] * matriz[c * 2 + 1] }
                saida.putFloat(GanhoMath.amostra(l, ganho)); saida.putFloat(GanhoMath.amostra(r, ganho))
            } else {
                for (c in 0 until canais) saida.putFloat(GanhoMath.amostra(quadro[c], ganho))
            }
        }
        saida.flip()
        return saida
    }
}
