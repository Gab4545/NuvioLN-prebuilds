package space.nuvio.nativelegacy

import androidx.media3.common.C
import androidx.media3.common.Format
import androidx.media3.common.MimeTypes
import androidx.media3.common.util.UnstableApi
import androidx.media3.exoplayer.audio.AudioSink
import androidx.media3.exoplayer.audio.ForwardingAudioSink
import java.nio.ByteBuffer

// O AudioSink de sempre (DefaultAudioSink do DefaultRenderersFactory) com duas
// coisas na ENTRADA:
//  * informa ao C se o audio chega como PCM ou bitstream (passthrough/offload):
//    o reforco de volume (F07, cacheboost) depende disso (nativeAudioEstado);
//  * velocidade diferente de 1x exige PCM decodificado (o Sonic muda o relogio).
// Ate 06/11 tambem copiava o PCM para a sincronia por audio em C (AudioSyncTap,
// audsync.c); essa sincronia agora e a do NuvioTV-Reshaped (audiosync/), com a
// escuta dela (PlaybackAudioTap) dentro deste sink.
// Saida de audio (SaidaAudioEscolha): `aceita` diz que bitstream a escolha deixa
// passar (o da fonte e o AC3/E-AC3 do FFmpeg); float so com `floatPermitido`
// (LPCM 24 a 1x). Quando o sink de baixo tem float ligado (`floatAbaixo`, LPCM 24)
// e o float nao vale (velocidade: o Sonic so faz inteiro), o PCM de alta
// resolucao vira 16 bits AQUI. No caminho float o DefaultAudioSink pula os
// processadores dele: o ganho (F07) e a mistura estereo vao AQUI, em float (PcmFloat).
// AC3/E-AC3 do FFmpeg chegam com varios syncframes por buffer: contados (Ac3Quadros).
@androidx.annotation.OptIn(UnstableApi::class)
class SaidaAudioSink(sink: AudioSink, private val estado: (Int) -> Unit,
                     private val forcePcm: () -> Boolean = { false },
                     private val adopted: () -> Boolean = { true },
                     private val aceita: (Int) -> Boolean = { true },
                     private val floatPermitido: () -> Boolean = { false },
                     private val floatAbaixo: Boolean = false,
                     private val ganho: () -> Float = { 1f },
                     private val downmix: Boolean = false) : ForwardingAudioSink(sink) {
    // Contributor's audio-feed tracing (AudioFeedDiagnostics, off by default):
    // times each sink write of the adopted player. Reshaped's tap is the inner
    // PlaybackAudioTap, so its time is inside "NuvioAudioSink" here.
    private val feedTiming = if (AudioFeedDiagnostics.enabled) AudioFeedTiming() else null
    companion object {
        const val FMT_NENHUM = 0
        const val FMT_PCM = 1
        const val FMT_BITSTREAM = 2
    }
    // configure(): hi-res PCM converted to 16 bits here, and its encoding.
    private var converter = false
    // LPCM 24: hi-res PCM goes down as float, with gain/downmix applied here.
    private var floatEstagio = false
    private var canaisEntrada = 0
    private var matriz: FloatArray? = null
    private var encEntrada = C.ENCODING_INVALID
    private var ac3 = false
    // The buffer being converted (the renderer hands the same one until it is consumed).
    private var origem: ByteBuffer? = null
    private var convertido: ByteBuffer? = null
    // A buffer handed down as it is and not yet consumed: it must keep going down as it is.
    private var direto: ByteBuffer? = null

    override fun supportsFormat(format: Format): Boolean =
        getFormatSupport(format) != AudioSink.SINK_FORMAT_UNSUPPORTED

    override fun getFormatSupport(format: Format): Int {
        if (format.sampleMimeType == MimeTypes.AUDIO_RAW) {
            val s = super.getFormatSupport(format)
            // MediaCodec asks for float output only when the choice wants it (LPCM 24 at 1x).
            return if (s == AudioSink.SINK_FORMAT_SUPPORTED_DIRECTLY && Pcm16.altaResolucao(format.pcmEncoding) &&
                !floatPermitido()) AudioSink.SINK_FORMAT_SUPPORTED_WITH_TRANSCODING else s
        }
        if (forcePcm() || !bitstreamAceito(format)) return AudioSink.SINK_FORMAT_UNSUPPORTED
        return super.getFormatSupport(format)
    }

    override fun getFormatOffloadSupport(format: Format): androidx.media3.exoplayer.audio.AudioOffloadSupport =
        if (forcePcm() || !bitstreamAceito(format)) androidx.media3.exoplayer.audio.AudioOffloadSupport.DEFAULT_UNSUPPORTED
        else super.getFormatOffloadSupport(format)

    private fun bitstreamAceito(format: Format): Boolean {
        val e = SaidaAudioEscolha.encodingDe(format.sampleMimeType) ?: return true
        return aceita(e)
    }

    override fun configure(inputFormat: Format, specifiedBufferSize: Int, outputChannels: IntArray?) {
        val raw = MimeTypes.AUDIO_RAW == inputFormat.sampleMimeType
        val pcm = raw && inputFormat.channelCount > 0 && inputFormat.sampleRate > 0 && when (inputFormat.pcmEncoding) {
            C.ENCODING_PCM_8BIT, C.ENCODING_PCM_16BIT, C.ENCODING_PCM_24BIT, C.ENCODING_PCM_32BIT, C.ENCODING_PCM_FLOAT -> true
            else -> false
        }
        estado(if (pcm) FMT_PCM else if (raw) FMT_NENHUM else FMT_BITSTREAM)
        val altaRes = floatAbaixo && raw && Pcm16.altaResolucao(inputFormat.pcmEncoding)
        converter = altaRes && !floatPermitido()
        floatEstagio = altaRes && !converter
        encEntrada = inputFormat.pcmEncoding
        canaisEntrada = inputFormat.channelCount
        matriz = if (floatEstagio && downmix && canaisEntrada in 3..8) StereoDownmixMatrix.coefficients(canaisEntrada) else null
        ac3 = inputFormat.sampleMimeType == MimeTypes.AUDIO_AC3 || inputFormat.sampleMimeType == MimeTypes.AUDIO_E_AC3
        origem = null; convertido = null; direto = null
        val formato = when {
            converter -> inputFormat.buildUpon().setPcmEncoding(C.ENCODING_PCM_16BIT).build()
            floatEstagio -> inputFormat.buildUpon().setPcmEncoding(C.ENCODING_PCM_FLOAT)
                .setChannelCount(if (matriz != null) 2 else canaisEntrada).build()
            else -> inputFormat
        }
        super.configure(formato, specifiedBufferSize, if (matriz != null) null else outputChannels)
    }

    override fun handleBuffer(buffer: ByteBuffer, presentationTimeUs: Long, encodedAccessUnitCount: Int): Boolean {
        val pendente = convertido.takeIf { origem === buffer }
        val g = ganho()
        if (converter || pendente != null || (floatEstagio && direto !== buffer &&
                (matriz != null || g > 1f || encEntrada != C.ENCODING_PCM_FLOAT))) {
            val pronto = pendente ?: (if (converter) Pcm16.converter(buffer, encEntrada)
                else PcmFloat.processar(buffer, encEntrada, canaisEntrada, matriz, g))
                .also { convertido = it; origem = buffer }
            val ok = entregar(pronto, presentationTimeUs, encodedAccessUnitCount)
            if (ok) { buffer.position(buffer.limit()); origem = null; convertido = null }
            return ok
        }
        // FFmpeg's encoder writes every finished syncframe of a packet into one buffer.
        val unidades = if (ac3 && encodedAccessUnitCount == 1) Ac3Quadros.contar(buffer) else encodedAccessUnitCount
        val ok = entregar(buffer, presentationTimeUs, unidades)
        direto = if (ok) null else buffer
        return ok
    }

    private fun entregar(buffer: ByteBuffer, presentationTimeUs: Long, encodedAccessUnitCount: Int): Boolean {
        val timing = feedTiming
        if (AudioFeedDiagnostics.enabled && timing != null && adopted()) {
            AudioFeedDiagnostics.select(timing)
            val start = System.nanoTime(); val position = buffer.position()
            android.os.Trace.beginSection("NuvioAudioSink")
            val result = try { super.handleBuffer(buffer, presentationTimeUs, encodedAccessUnitCount) } finally { android.os.Trace.endSection() }
            timing.record(start, start, System.nanoTime(), (buffer.position() - position).coerceAtLeast(0), result)
            return result
        }
        return super.handleBuffer(buffer, presentationTimeUs, encodedAccessUnitCount)
    }

    override fun flush() {
        origem = null; convertido = null; direto = null
        feedTiming?.resetContinuity()
        super.flush()
    }
}
