package space.nuvio.nativelegacy

import android.content.Context
import android.content.IntentFilter
import android.media.AudioDeviceInfo
import android.media.AudioManager
import android.provider.Settings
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

    /**
     * [hdmi-diag]: what else the box knows about the TV, to see whether Auto can tell a
     * stereo-only TV when Media3's route claims AC3/E-AC3/DTS (SEI-120G + 2010 Sony: every
     * bitstream silent, E-AC3 "Unsupported audio signal"). Lines of at most ~400 chars.
     */
    fun diagnostico(context: Context): List<String> {
        val out = ArrayList<String>()
        fun add(s: String) { out += "[hdmi-diag] " + s.take(400) }
        try {
            val am = context.getSystemService(Context.AUDIO_SERVICE) as AudioManager
            for (d in am.getDevices(AudioManager.GET_DEVICES_OUTPUTS)) {
                add("device type=${d.type} name=${d.productName} encodings=${d.encodings.joinToString(",")} " +
                    "channels=${d.channelCounts.joinToString(",")} masks=${d.channelMasks.joinToString(",")} " +
                    "rates=${d.sampleRates.joinToString(",")}" +
                    if (d.type == AudioDeviceInfo.TYPE_HDMI || d.type == AudioDeviceInfo.TYPE_HDMI_ARC) " (hdmi)" else "")
            }
        } catch (e: Throwable) { add("devices: $e") }
        try {
            val i = androidx.media3.common.util.Util.registerReceiverNotExported(context, null, IntentFilter(AudioManager.ACTION_HDMI_AUDIO_PLUG))
            if (i == null) add("hdmi plug intent: none")
            else add("hdmi plug state=${i.getIntExtra(AudioManager.EXTRA_AUDIO_PLUG_STATE, -1)} " +
                "encodings=${i.getIntArrayExtra(AudioManager.EXTRA_ENCODINGS)?.joinToString(",")} " +
                "maxCh=${i.getIntExtra(AudioManager.EXTRA_MAX_CHANNEL_COUNT, -1)}")
        } catch (e: Throwable) { add("hdmi plug: $e") }
        try {
            val cr = context.contentResolver
            add("global encoded_surround_output=${Settings.Global.getString(cr, "encoded_surround_output")} " +
                "encoded_surround_output_enabled_formats=${Settings.Global.getString(cr, "encoded_surround_output_enabled_formats")} " +
                "external_surround_sound_enabled=${Settings.Global.getString(cr, "external_surround_sound_enabled")} " +
                "use_external_surround_sound_flag=${Settings.Global.getString(cr, "use_external_surround_sound_flag")}")
        } catch (e: Throwable) { add("global: $e") }
        // Vendor settings that name the digital output (Amlogic "Digital sounds" and kin).
        try {
            context.contentResolver.query(Settings.Global.CONTENT_URI, arrayOf("name", "value"), null, null, null)?.use { c ->
                val achados = ArrayList<String>()
                val nomes = Regex("(?i)audio|sound|surround|hdmi|digital|spdif|passthrough|dolby|dts")
                while (c.moveToNext()) {
                    val n = c.getString(0) ?: continue
                    if (nomes.containsMatchIn(n))
                        achados += "$n=${c.getString(1)}"
                }
                achados.chunked(8).forEach { add("global* " + it.joinToString(" ")) }
                if (achados.isEmpty()) add("global*: none")
            } ?: add("global*: no cursor")
        } catch (e: Throwable) { add("global*: $e") }
        // Amlogic: the TV's own EDID audio blocks and the digital output mode, if readable.
        for (f in arrayOf("/sys/class/amhdmitx/amhdmitx0/aud_cap", "/sys/class/amhdmitx/amhdmitx0/disp_cap",
                          "/sys/class/audiodsp/digital_raw", "/sys/class/audiodsp/digital_codec")) {
            try {
                val t = java.io.File(f).readText().replace('\n', ' ').replace(Regex("\\s+"), " ").trim()
                if (t.isEmpty()) add("$f: (empty)")
                else t.take(1500).chunked(360).forEach { add("$f: $it") }
            } catch (e: Throwable) { add("$f: ${e.javaClass.simpleName}") }
        }
        try {
            val am = context.getSystemService(Context.AUDIO_SERVICE) as AudioManager
            for (k in arrayOf("hdmi_format", "digital_output_format", "HDMI_FORMATS", "hdmi_encodings")) {
                val v = am.getParameters(k)
                if (!v.isNullOrEmpty()) add("param $k -> $v")
            }
        } catch (e: Throwable) { add("params: $e") }
        return out
    }
}
