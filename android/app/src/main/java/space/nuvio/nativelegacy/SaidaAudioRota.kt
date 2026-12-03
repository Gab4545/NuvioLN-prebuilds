package space.nuvio.nativelegacy

import android.content.Context
import androidx.media3.common.AudioAttributes
import androidx.media3.common.C
import androidx.media3.common.util.UnstableApi
import androidx.media3.exoplayer.audio.AudioCapabilities

// The route as Media3 sees it (HDMI ELD / audio profiles; Bluetooth and the TV
// speakers report PCM only), snapshotted per decision like NuvioTV's
// buildStableAudioCapabilities: the bitstreams the decision rules know, DTS
// when only DTS-HD/DTS:X is reported, and the PCM channel limit.
@androidx.annotation.OptIn(UnstableApi::class)
object SaidaAudioRota {
    private val CONHECIDAS = intArrayOf(C.ENCODING_AC3, C.ENCODING_E_AC3, C.ENCODING_E_AC3_JOC,
        C.ENCODING_DTS, C.ENCODING_DTS_HD, C.ENCODING_DOLBY_TRUEHD)

    // supportsFormat asks per track and per renderer: one read per second is plenty.
    @Volatile private var cache: Pair<Long, RotaAudio>? = null

    fun atual(context: Context): RotaAudio {
        val agora = android.os.SystemClock.elapsedRealtime()
        cache?.let { if (agora - it.first < 1000L) return it.second }
        return ler(context).also { cache = agora to it }
    }

    private fun ler(context: Context): RotaAudio = try {
        val caps = AudioCapabilities.getCapabilities(context, AudioAttributes.DEFAULT, null)
        val encs = HashSet<Int>()
        for (e in CONHECIDAS) if (caps.supportsEncoding(e)) encs += e
        if (C.ENCODING_DTS !in encs && (caps.supportsEncoding(C.ENCODING_DTS_HD) ||
                caps.supportsEncoding(C.ENCODING_DTS_UHD_P2))) encs += C.ENCODING_DTS
        RotaAudio(encs, caps.maxChannelCount.coerceAtLeast(2))
    } catch (e: Exception) {
        RotaAudio.SO_PCM
    }
}
