package space.nuvio.nativelegacy

import android.content.Context
import android.os.Handler
import android.util.Log
import androidx.media3.common.C
import androidx.media3.common.Format
import androidx.media3.common.util.UnstableApi
import androidx.media3.decoder.ffmpeg.FfmpegAudioRenderer
import androidx.media3.decoder.ffmpeg.FfmpegLibrary
import androidx.media3.exoplayer.Renderer
import androidx.media3.exoplayer.RendererCapabilities
import androidx.media3.exoplayer.audio.AudioRendererEventListener
import androidx.media3.exoplayer.audio.AudioSink
import androidx.media3.exoplayer.audio.MediaCodecAudioRenderer
import androidx.media3.exoplayer.mediacodec.MediaCodecAdapter
import androidx.media3.exoplayer.mediacodec.MediaCodecSelector

// Os renderers de audio do player com a Saida de audio (SaidaAudioEscolha):
// o da plataforma (MediaCodec/passthrough) primeiro, como sempre
// (EXTENSION_RENDERER_MODE_ON), mas recusando o que o FFmpeg tem de fazer
// (faixas do doador; DTS/TrueHD que a escolha converte; o AC3 5.1 do
// Automatico), e o FfmpegAudioRenderer com a politica de saida.
@androidx.annotation.OptIn(UnstableApi::class)
class SaidaAudio(private val context: Context, escolha: Int, private val velocidadePcm: () -> Boolean) {
    val escolha = SaidaAudioEscolha.valida(escolha)
    @Volatile var ffmpeg: FfmpegAudioRenderer? = null
        private set

    fun rota(): RotaAudio = SaidaAudioRota.atual(context)

    fun decidir(format: Format, viaFfmpeg: Boolean): DecisaoAudio =
        SaidaAudioEscolha.decidir(escolha, format.sampleMimeType, format.channelCount, rota(), velocidadePcm(), viaFfmpeg)

    /** The platform renderer refuses [format]: a donor track, or a conversion only FFmpeg does. */
    fun forcaFfmpeg(format: Format): Boolean {
        if (!FfmpegLibrary.isAvailable() || !FfmpegLibrary.supportsFormat(format)) return false
        // Donor tracks only exist while the donor is merged in, whatever the order of
        // setDonorMode (a playback-thread message) and the track selection.
        if (FfmpegAudioRenderer.isDonorFormat(format)) return true
        return decidir(format, viaFfmpeg = false).forcaFfmpeg
    }

    // Sink side.
    fun aceitaBitstream(encoding: Int) = SaidaAudioEscolha.aceitaBitstream(escolha, encoding, rota(), velocidadePcm())
    fun floatPermitido() = SaidaAudioEscolha.floatPermitido(escolha, velocidadePcm())
    val floatAbaixo get() = escolha == SaidaAudioEscolha.LPCM24
    fun tunelPermitido() = SaidaAudioEscolha.tunelPermitido(escolha, rota())

    /** The FFmpeg renderer's plan: the same rules without passthrough. */
    val politica = FfmpegAudioRenderer.OutputPolicy { format ->
        val d = decidir(format, viaFfmpeg = true)
        val kind = when (d.tipo) {
            SaidaAudioEscolha.AC3 -> FfmpegAudioRenderer.OutputPlan.KIND_AC3
            SaidaAudioEscolha.E_AC3 -> FfmpegAudioRenderer.OutputPlan.KIND_E_AC3
            SaidaAudioEscolha.PCM_FLOAT -> FfmpegAudioRenderer.OutputPlan.KIND_PCM_FLOAT
            else -> FfmpegAudioRenderer.OutputPlan.KIND_PCM_16
        }
        FfmpegAudioRenderer.OutputPlan(kind, d.canais, d.bitrate, d.coreOnly, d.downmixDecoder)
    }

    /** One line per track start (onAudioInputFormatChanged). */
    fun linha(format: Format): String {
        val doador = FfmpegAudioRenderer.isDonorFormat(format)
        val d = decidir(format, viaFfmpeg = doador)
        return SaidaAudioEscolha.linha(escolha, format.sampleMimeType, format.channelCount, rota(), d, doador)
    }

    /** DefaultRenderersFactory.buildAudioRenderers, with these two renderers. */
    fun renderers(codecs: MediaCodecAdapter.Factory, selector: MediaCodecSelector, fallback: Boolean,
                  sink: AudioSink, handler: Handler, listener: AudioRendererEventListener, out: ArrayList<Renderer>) {
        out.add(object : MediaCodecAudioRenderer(context, codecs, selector, fallback, handler, listener, sink) {
            override fun supportsFormat(mediaCodecSelector: MediaCodecSelector, format: Format): Int =
                if (forcaFfmpeg(format)) RendererCapabilities.create(C.FORMAT_UNSUPPORTED_SUBTYPE)
                else super.supportsFormat(mediaCodecSelector, format)
        })
        try {
            val r = FfmpegAudioRenderer(handler, listener, sink)
            r.setOutputPolicy(politica)
            FfmpegAudioRenderer.eventLog = FfmpegAudioRenderer.EventLog { Log.i(TAG, it); NvPlayer.logAudioSaida(it) }
            ffmpeg = r
            out.add(r)
        } catch (e: Throwable) {
            Log.w(TAG, "[audio-out] FFmpeg renderer unavailable: $e")
        }
    }

    companion object { private const val TAG = "NuvioAudioOut" }
}
