package space.nuvio.nativelegacy

import android.os.Looper
import android.util.Log
import androidx.media3.common.C
import androidx.media3.common.DrmInitData
import androidx.media3.common.Format
import androidx.media3.common.MediaItem
import androidx.media3.common.MimeTypes
import androidx.media3.common.util.UnstableApi
import androidx.media3.exoplayer.analytics.PlayerId
import androidx.media3.exoplayer.drm.DefaultDrmSessionManager
import androidx.media3.exoplayer.drm.DrmSession
import androidx.media3.exoplayer.drm.DrmSessionEventListener
import androidx.media3.exoplayer.drm.DrmSessionManager
import androidx.media3.exoplayer.drm.DrmSessionManagerProvider
import androidx.media3.exoplayer.drm.FrameworkMediaDrm
import androidx.media3.exoplayer.drm.LocalMediaDrmCallback
import androidx.media3.extractor.mp4.PsshAtomUtil
import java.nio.ByteBuffer
import java.util.UUID

/**
 * CLEARKEY (CNC Verse JioTV+, 05/12). The add-on's DASH-to-HLS converter hands back fMP4 that is
 * still CENC-encrypted; the keys travel in the source URL as `clearkey=KID:KEY,KID:KEY,...`
 * (hex, base64url accepted). Same approach as NuvioTV's ClearKeyDrmSessionManager: the license is
 * answered locally (a W3C ClearKey JWK set), and every audio/video format gets one common-system
 * PSSH with all the known KIDs, so a Widevine-only PSSH, an HLS ClearKey EXT-X-KEY Media3 does not
 * parse, or no PSSH at all play the same way. The TVs do the same in the Live TV proxy
 * (src/cenc_ts.c). Keys are secret: only the first 8 hex digits of each KID ever reach the log.
 */
@UnstableApi
object ChaveClara {
    class Par(val kid: ByteArray, val chave: ByteArray)

    /** The `clearkey=` pairs of the URL's query (none when absent or all invalid). */
    fun daUrl(url: String?): List<Par> {
        if (url == null) return emptyList()
        val q = url.indexOf('?')
        if (q < 0) return emptyList()
        val consulta = url.substring(q + 1).substringBefore('#')
        val bruto = consulta.split('&').firstOrNull { it.startsWith("clearkey=") }?.substring(9) ?: return emptyList()
        return dePares(decodificar(bruto))
    }

    /** "3c788870,8dfc8dae": the start of each KID, for the log. Never a key. */
    fun kids(pares: List<Par>): String = pares.joinToString(",") { hex(it.kid).take(8) }

    /** The W3C ClearKey JSON Web Key set the CDM takes as the license. */
    fun licenca(pares: List<Par>): String =
        pares.joinToString(",", prefix = "{\"keys\":[", postfix = "],\"type\":\"temporary\"}") {
            "{\"kty\":\"oct\",\"kid\":\"${base64Url(it.kid)}\",\"k\":\"${base64Url(it.chave)}\"}"
        }

    /** "kid:key,kid:key" (`,` or `;`, hex or base64url sides): the add-on's behaviorHints.clearKeys. */
    fun dePares(txt: String?): List<Par> {
        if (txt.isNullOrBlank()) return emptyList()
        return txt.split(',', ';').mapNotNull { par ->
            val d = par.indexOf(':')
            if (d <= 0) return@mapNotNull null
            val kid = bytes16(par.substring(0, d).trim()) ?: return@mapNotNull null
            val chave = bytes16(par.substring(d + 1).trim()) ?: return@mapNotNull null
            Par(kid, chave)
        }.distinctBy { hex(it.kid) }
    }

    /**
     * For DefaultMediaSourceFactory: a ClearKey manager for an item whose URL carries keys, or whose
     * add-on sent them in behaviorHints.clearKeys (`doAddon` asks the native core by URL), and
     * exactly what Media3's default provider gives the app's items otherwise (they never set a
     * DrmConfiguration): DRM_UNSUPPORTED.
     */
    fun provedor(doAddon: (String) -> String): DrmSessionManagerProvider = DrmSessionManagerProvider { item: MediaItem ->
        val url = item.localConfiguration?.uri?.toString()
        var origem = "URL"
        val pares = daUrl(url).ifEmpty {
            origem = "behaviorHints"
            if (url == null) emptyList() else dePares(runCatching { doAddon(url) }.getOrNull())
        }
        if (pares.isEmpty()) DrmSessionManager.DRM_UNSUPPORTED
        else {
            Log.i("NvPlayer", "[clearkey] android: ${pares.size} chave(s) ($origem), kid ${kids(pares)}")
            Gerente(pares)
        }
    }

    private class Gerente(pares: List<Par>) : DrmSessionManager {
        private val delegado: DrmSessionManager = DefaultDrmSessionManager.Builder()
            .setUuidAndExoMediaDrmProvider(C.CLEARKEY_UUID, FrameworkMediaDrm.DEFAULT_PROVIDER)
            .setMultiSession(true)
            .build(LocalMediaDrmCallback(licenca(pares).toByteArray(Charsets.UTF_8)))
        private val dados = DrmInitData.SchemeData(
            C.COMMON_PSSH_UUID, MimeTypes.VIDEO_MP4,
            PsshAtomUtil.buildPsshAtom(C.COMMON_PSSH_UUID,
                pares.map { ByteBuffer.wrap(it.kid).let { b -> UUID(b.long, b.long) } }.toTypedArray(), null))

        override fun prepare() = delegado.prepare()
        override fun release() = delegado.release()
        override fun setPlayer(playbackLooper: Looper, playerId: PlayerId) = delegado.setPlayer(playbackLooper, playerId)
        override fun preacquireSession(eventDispatcher: DrmSessionEventListener.EventDispatcher?, format: Format) =
            delegado.preacquireSession(eventDispatcher, comChave(format))
        override fun acquireSession(eventDispatcher: DrmSessionEventListener.EventDispatcher?, format: Format): DrmSession? =
            delegado.acquireSession(eventDispatcher, comChave(format))
        override fun getCryptoType(format: Format): Int = delegado.getCryptoType(comChave(format))

        // Text and image tracks stay as they are: their renderers take no DRM.
        private fun comChave(f: Format): Format {
            if (f.drmInitData == null && !MimeTypes.isVideo(f.sampleMimeType) && !MimeTypes.isAudio(f.sampleMimeType)) return f
            return f.buildUpon().setDrmInitData(DrmInitData(f.drmInitData?.schemeType ?: C.CENC_TYPE_cenc, dados)).build()
        }
    }

    private fun decodificar(s: String): String {
        val out = StringBuilder()
        var i = 0
        while (i < s.length) {
            val c = s[i]
            if (c == '%' && i + 2 < s.length) {
                val v = s.substring(i + 1, i + 3).toIntOrNull(16)
                if (v != null) { out.append(v.toChar()); i += 3; continue }
            }
            out.append(c); i++
        }
        return out.toString()
    }

    private fun bytes16(s: String): ByteArray? {
        val semTraco = s.replace("-", "")
        if (semTraco.length == 32 && semTraco.all { it.isDigit() || it.lowercaseChar() in 'a'..'f' })
            return ByteArray(16) { semTraco.substring(2 * it, 2 * it + 2).toInt(16).toByte() }
        val b64 = s.trimEnd('=')
        if (b64.length != 22) return null
        val out = ByteArray(16)
        var acc = 0
        var bits = 0
        var o = 0
        for (c in b64) {
            val v = when (c) {
                in 'A'..'Z' -> c - 'A'
                in 'a'..'z' -> c - 'a' + 26
                in '0'..'9' -> c - '0' + 52
                '-', '+' -> 62
                '_', '/' -> 63
                else -> return null
            }
            acc = (acc shl 6) or v
            bits += 6
            if (bits >= 8) {
                bits -= 8
                if (o < 16) out[o++] = (acc shr bits).toByte()
                acc = acc and ((1 shl bits) - 1)
            }
        }
        return if (o == 16) out else null
    }

    private const val B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"

    internal fun base64Url(b: ByteArray): String {
        val out = StringBuilder()
        var i = 0
        while (i < b.size) {
            val n = minOf(3, b.size - i)
            var v = 0
            for (k in 0 until 3) v = (v shl 8) or (if (k < n) b[i + k].toInt() and 0xFF else 0)
            for (k in 0 until n + 1) out.append(B64[(v shr (18 - 6 * k)) and 63])
            i += 3
        }
        return out.toString()
    }

    internal fun hex(b: ByteArray): String = b.joinToString("") { "%02x".format(it.toInt() and 0xFF) }
}
