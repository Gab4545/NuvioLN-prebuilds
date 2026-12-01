@file:androidx.annotation.OptIn(androidx.media3.common.util.UnstableApi::class)

package space.nuvio.nativelegacy

import android.net.Uri
import android.os.SystemClock
import android.util.Log
import androidx.media3.common.C
import androidx.media3.common.DataReader
import androidx.media3.common.Format
import androidx.media3.common.MediaItem
import androidx.media3.common.Timeline
import androidx.media3.common.util.ParsableByteArray
import androidx.media3.decoder.DecoderInputBuffer
import androidx.media3.exoplayer.FormatHolder
import androidx.media3.exoplayer.LoadingInfo
import androidx.media3.exoplayer.MetadataRetriever
import androidx.media3.exoplayer.SeekParameters
import androidx.media3.exoplayer.source.FilteringMediaSource
import androidx.media3.exoplayer.source.MediaPeriod
import androidx.media3.exoplayer.source.MediaSource
import androidx.media3.exoplayer.source.MergingMediaSource
import androidx.media3.exoplayer.source.ProgressiveMediaSource
import androidx.media3.exoplayer.source.SampleStream
import androidx.media3.exoplayer.source.TrackGroupArray
import androidx.media3.exoplayer.source.WrappingMediaSource
import androidx.media3.exoplayer.trackselection.ExoTrackSelection
import androidx.media3.exoplayer.trackselection.FixedTrackSelection
import androidx.media3.exoplayer.upstream.Allocator
import androidx.media3.exoplayer.upstream.DefaultLoadErrorHandlingPolicy
import androidx.media3.extractor.Extractor
import androidx.media3.extractor.ExtractorInput
import androidx.media3.extractor.ExtractorOutput
import androidx.media3.extractor.ExtractorsFactory
import androidx.media3.extractor.PositionHolder
import androidx.media3.extractor.SeekMap
import androidx.media3.extractor.SniffFailure
import androidx.media3.extractor.TrackOutput
import androidx.media3.extractor.text.SubtitleParser
import space.nuvio.nativelegacy.audiosync.AudioSampleSink
import space.nuvio.nativelegacy.audiosync.AudioSyncExtractorsFactory
import java.io.IOException
import java.util.concurrent.TimeUnit
import java.util.concurrent.TimeoutException

// AUDIO FROM ANOTHER SOURCE (donor) on Android: the picture of the playing file
// with the audio of another release of the same title. C decides everything
// (src/dts/doador_android.c, src/video_android.c); this file executes it.
//
// One merged source: MergingMediaSource(file, donor audio).
//   - The file (child 0) is the player's own source (ParaleloDataSource, cache,
//     tap) behind ArquivoFonte, whose period additionally keeps the file's own
//     audio tracks selected ("hidden") while the renderer plays the donor, so
//     the donor stream can switch to one of them in follow stretches (origem 1).
//   - The donor (child 1) is ProgressiveMediaSource over ONE connection
//     (DoadorHttp, counted in MediaHttpBudget), audio tracks only
//     (FilteringMediaSource), behind DoadorMapeada, whose period maps its sample
//     times onto the file's timeline with C's DoaMapa (file = k*donor + offset
//     per stretch), positions/seeks the donor child per stretch and never lets
//     a donor error fail playback.
// Donor Format.id is "doa:<container id>" (set at the extractor, so the period
// and the renderer see it; MergingMediaSource then shows "1:doa:<id>" in the
// player's track groups). Part A's FfmpegAudioRenderer forces FFmpeg for these,
// resamples by k and fills timestamp gaps with silence: holes in the map
// (origem 2, a donor starting after the picture) are simply not fed.
internal object DoadorFonte {
    private const val TAG = "nuvio-doador"
    const val PREFIXO = "doa:"

    /** The active donor session (the taps read it from loader threads). */
    @Volatile var ativa: DoadorSessao? = null
    @Volatile private var quer = false
    @Volatile private var querEm = 0L

    /** "doa:2" (donor period, renderer input) or "1:doa:2" (merged track groups). */
    fun ehDoador(f: Format?): Boolean {
        val id = f?.id ?: return false
        return id.startsWith(PREFIXO) || id.contains(":$PREFIXO")
    }

    /** Container track id from a Format.id ("2", "0:2", "1:doa:2", TS "1/257"); 0 = unknown. */
    fun idContainer(id: String?): Int {
        if (id.isNullOrEmpty()) return 0
        var s = id.substringAfterLast(':')
        if ('/' in s) s = s.substringAfterLast('/')
        return s.toIntOrNull()?.takeIf { it in 1..0x7FFF } ?: 0
    }

    /** Live tap gate: off without a donor session; with one, C's answer cached for 200 ms. */
    fun querPacotes(): Boolean {
        if (ativa == null) return false
        val agora = SystemClock.uptimeMillis()
        if (agora - querEm >= 200L) {
            querEm = agora
            quer = try { NvPlayer.nativeDoadorQuer() } catch (_: UnsatisfiedLinkError) { false }
        }
        return quer
    }

    /** The file's extractors with the donor tap (fonte 0). */
    fun tapArquivo(f: ExtractorsFactory): ExtractorsFactory = AudioSyncExtractorsFactory(f, Tap(0))

    /** Compressed audio as demuxed, container time (not mapped), to C while a capture wants it. */
    private class Tap(private val fonte: Int) : AudioSampleSink {
        override fun wantsSamples(format: Format): Boolean = querPacotes()
        override fun onSample(format: Format, timeUs: Long, data: ByteArray, offset: Int, size: Int) {
            if (ativa == null || size <= 0) return
            val bytes = if (offset == 0) data else data.copyOfRange(offset, offset + size)
            try { NvPlayer.nativeDoadorPacote(fonte, idContainer(format.id), timeUs, bytes, size) }
            catch (_: UnsatisfiedLinkError) { }
        }
        override fun onDiscontinuity() {}
    }

    private fun extratoresDoador(tap: Boolean): ExtractorsFactory {
        val base = ExtratoresSemRange(SessaoSemRange())
        return IdsDoador(if (tap) AudioSyncExtractorsFactory(base, Tap(1)) else base)
    }

    /** The merged source: [arquivo] is the player's own source for the file. */
    fun criar(arquivo: MediaSource, s: DoadorSessao): MediaSource {
        val (ua, props) = DoadorHttp.cabecalhos(s.cab)
        val doador = ProgressiveMediaSource.Factory(DoadorHttp.Fabrica(ua, props, "player-doador", s.saude), extratoresDoador(true))
            .setLoadErrorHandlingPolicy(DefaultLoadErrorHandlingPolicy(3))
            .createMediaSource(MediaItem.fromUri(s.url))
        return MergingMediaSource(ArquivoFonte(arquivo, s), DoadorMapeada(FilteringMediaSource(doador, C.TRACK_TYPE_AUDIO), s))
    }

    /** Blocking probe (a C worker thread): one line per audio track "id|mime|lang|channels|label". */
    fun sondar(url: String, cab: String): String {
        val (ua, props) = DoadorHttp.cabecalhos(cab)
        val fabrica = ProgressiveMediaSource.Factory(DoadorHttp.Fabrica(ua, props, "player-sonda", null), extratoresDoador(false))
            .setLoadErrorHandlingPolicy(DefaultLoadErrorHandlingPolicy(1))
        @Suppress("DEPRECATION")
        val futuro = MetadataRetriever.retrieveMetadata(fabrica, MediaItem.fromUri(url))
        val grupos = try { futuro.get(10, TimeUnit.SECONDS) } catch (e: TimeoutException) {
            futuro.cancel(true)
            Log.w(TAG, "[doador] android: probe timed out")
            return ""
        }
        fun limpo(t: String?) = (t ?: "").replace('|', '/').replace('\n', ' ').replace('\r', ' ')
        val sb = StringBuilder()
        for (g in 0 until grupos.length) {
            val tg = grupos.get(g)
            if (tg.type != C.TRACK_TYPE_AUDIO) continue
            for (i in 0 until tg.length) {
                val f = tg.getFormat(i)
                sb.append(idContainer(f.id)).append('|').append(limpo(f.sampleMimeType)).append('|')
                    .append(limpo(f.language)).append('|').append(f.channelCount.coerceAtLeast(0)).append('|')
                    .append(limpo(f.label)).append('\n')
            }
        }
        return sb.toString()
    }
}

/** One donor session (doadorAbrir .. doadorFechar or the next title). The period objects run on the
 *  playback thread; [evento] posts to the main thread. */
internal class DoadorSessao(
    val url: String,
    val cab: String,
    @Volatile var trilhaDoador: Int,
    mapa: DoaMapa,
    private val evento: (tipo: Int, a: Int, b: Long, texto: String) -> Unit,
) {
    @Volatile var mapa: DoaMapa = mapa
        private set
    @Volatile var versao = 0
        private set
    @Volatile var falhou = false
    @Volatile var encerrada = false
    val saude = DoadorSaude()
    // The file's own audio tracks the file period keeps selected while the donor plays
    // (container id -> stream), and the one the donor stream reads now (follow).
    @Volatile var ocultas: Map<Int, SampleStream> = emptyMap()
    @Volatile var ocultaEmUso = Int.MIN_VALUE
    @Volatile private var primeiraAmostra = false

    fun definirMapa(m: DoaMapa) { mapa = m; versao++ }

    fun oculta(id: Int): SampleStream? {
        val o = ocultas
        return if (id >= 0) o[id] else null
    }

    fun ocultaQualquer(id: Int): SampleStream? = oculta(id) ?: ocultas.values.firstOrNull()

    fun avisar(tipo: Int, a: Int, b: Long, texto: String) { if (!encerrada) evento(tipo, a, b, texto) }

    fun primeira(tUs: Long) {
        if (primeiraAmostra) return
        primeiraAmostra = true
        avisar(2, 0, tUs, "")
    }

    /** Fatal donor error (prepare, loader): reported once; playback goes on with the file's audio. */
    fun falha(e: Throwable) {
        if (falhou) return
        falhou = true
        val motivo = e.javaClass.simpleName + (if (e is DoadorHttp.Erro) ": ${e.message}" else "") +
            (e.cause?.let { c -> " < " + c.javaClass.simpleName + (if (c is DoadorHttp.Erro) ": ${c.message}" else "") } ?: "")
        avisar(3, 0, 0L, motivo)
    }
}

// ---------------------------------------------------------------------------
// Donor ids: "doa:<id>" on every audio track the donor's extractor declares.

private class IdsDoador(private val delegate: ExtractorsFactory) : ExtractorsFactory {
    override fun createExtractors(): Array<Extractor> = embrulhar(delegate.createExtractors())
    override fun createExtractors(uri: Uri, responseHeaders: Map<String, List<String>>): Array<Extractor> =
        embrulhar(delegate.createExtractors(uri, responseHeaders))
    override fun setSubtitleParserFactory(subtitleParserFactory: SubtitleParser.Factory): ExtractorsFactory {
        delegate.setSubtitleParserFactory(subtitleParserFactory); return this
    }
    @Suppress("OVERRIDE_DEPRECATION")
    override fun experimentalSetTextTrackTranscodingEnabled(textTrackTranscodingEnabled: Boolean): ExtractorsFactory {
        @Suppress("DEPRECATION")
        delegate.experimentalSetTextTrackTranscodingEnabled(textTrackTranscodingEnabled); return this
    }
    override fun experimentalSetCodecsToParseWithinGopSampleDependencies(codecsToParseWithinGopSampleDependencies: Int): ExtractorsFactory {
        delegate.experimentalSetCodecsToParseWithinGopSampleDependencies(codecsToParseWithinGopSampleDependencies); return this
    }
    private fun embrulhar(e: Array<Extractor>): Array<Extractor> = Array(e.size) { ExtratorDoador(e[it]) }
}

private class ExtratorDoador(private val delegate: Extractor) : Extractor {
    override fun sniff(input: ExtractorInput): Boolean = delegate.sniff(input)
    override fun getSniffFailureDetails(): List<SniffFailure> = delegate.sniffFailureDetails
    override fun init(output: ExtractorOutput) = delegate.init(SaidaDoador(output))
    override fun read(input: ExtractorInput, seekPosition: PositionHolder): Int = delegate.read(input, seekPosition)
    override fun seek(position: Long, timeUs: Long) = delegate.seek(position, timeUs)
    override fun release() = delegate.release()
    override fun getUnderlyingImplementation(): Extractor = delegate.underlyingImplementation
}

private class SaidaDoador(private val delegate: ExtractorOutput) : ExtractorOutput {
    private val audios = HashMap<Int, TrackOutput>()
    override fun track(id: Int, type: Int): TrackOutput {
        val out = delegate.track(id, type)
        if (type != C.TRACK_TYPE_AUDIO) return out
        return audios.getOrPut(id) { TrilhaDoador(out) }
    }
    override fun endTracks() = delegate.endTracks()
    override fun seekMap(seekMap: SeekMap) = delegate.seekMap(seekMap)
}

private class TrilhaDoador(private val delegate: TrackOutput) : TrackOutput {
    override fun format(format: Format) {
        val id = format.id
        delegate.format(if (id != null && id.startsWith(DoadorFonte.PREFIXO)) format
                        else format.buildUpon().setId(DoadorFonte.PREFIXO + (id ?: "")).build())
    }
    override fun durationUs(durationUs: Long) = delegate.durationUs(durationUs)
    override fun sampleData(input: DataReader, length: Int, allowEndOfInput: Boolean, sampleDataPart: Int): Int =
        delegate.sampleData(input, length, allowEndOfInput, sampleDataPart)
    override fun sampleData(data: ParsableByteArray, length: Int, sampleDataPart: Int) =
        delegate.sampleData(data, length, sampleDataPart)
    override fun sampleMetadata(timeUs: Long, flags: Int, size: Int, offset: Int, cryptoData: TrackOutput.CryptoData?) =
        delegate.sampleMetadata(timeUs, flags, size, offset, cryptoData)
}

// ---------------------------------------------------------------------------
// The file (child 0): its own audio tracks stay selected while the donor plays.

private class ArquivoFonte(fonte: MediaSource, private val s: DoadorSessao) : WrappingMediaSource(fonte) {
    override fun createPeriod(id: MediaSource.MediaPeriodId, allocator: Allocator, startPositionUs: Long): MediaPeriod =
        ArquivoPeriodo(mediaSource.createPeriod(id, allocator, startPositionUs), s)
    override fun releasePeriod(mediaPeriod: MediaPeriod) {
        val p = mediaPeriod as ArquivoPeriodo
        p.soltar()
        mediaSource.releasePeriod(p.filho)
    }
    override fun onChildSourceInfoRefreshed(newTimeline: Timeline) { refreshSourceInfo(newTimeline) }
}

private class ArquivoPeriodo(val filho: MediaPeriod, private val s: DoadorSessao) : MediaPeriod, MediaPeriod.Callback {
    private var cb: MediaPeriod.Callback? = null
    // One extra selection slot per audio group of the file (index into gruposAudio).
    private var gruposAudio = IntArray(0)
    private var selOcultas = arrayOfNulls<ExoTrackSelection>(0)
    private var streamsOcultas = arrayOfNulls<SampleStream>(0)
    private var idsOcultas = IntArray(0)

    fun soltar() { s.ocultas = emptyMap() }

    override fun prepare(callback: MediaPeriod.Callback, positionUs: Long) { cb = callback; filho.prepare(this, positionUs) }
    override fun onPrepared(mediaPeriod: MediaPeriod) {
        val g = filho.getTrackGroups()
        val audio = ArrayList<Int>()
        for (i in 0 until g.length) if (g.get(i).type == C.TRACK_TYPE_AUDIO) audio.add(i)
        gruposAudio = audio.toIntArray()
        selOcultas = arrayOfNulls(gruposAudio.size)
        streamsOcultas = arrayOfNulls(gruposAudio.size)
        idsOcultas = IntArray(gruposAudio.size) { DoadorFonte.idContainer(g.get(gruposAudio[it]).getFormat(0).id) }
        cb?.onPrepared(this)
    }
    override fun onContinueLoadingRequested(source: MediaPeriod) { cb?.onContinueLoadingRequested(this) }
    override fun maybeThrowPrepareError() = filho.maybeThrowPrepareError()
    override fun getTrackGroups(): TrackGroupArray = filho.getTrackGroups()

    override fun selectTracks(selections: Array<ExoTrackSelection?>, mayRetainStreamFlags: BooleanArray,
                              streams: Array<SampleStream?>, streamResetFlags: BooleanArray, positionUs: Long): Long {
        val n = selections.size
        val m = gruposAudio.size
        if (m == 0) return filho.selectTracks(selections, mayRetainStreamFlags, streams, streamResetFlags, positionUs)
        // The renderer plays a file track (or the session is over/failed): no hidden ones.
        val rendererNoArquivo = selections.any { it != null && it.getTrackGroup().type == C.TRACK_TYPE_AUDIO }
        val querOcultas = !rendererNoArquivo && !s.falhou && !s.encerrada
        val grupos = filho.getTrackGroups()
        val sel = arrayOfNulls<ExoTrackSelection>(n + m)
        val may = BooleanArray(n + m)
        val st = arrayOfNulls<SampleStream>(n + m)
        val rf = BooleanArray(n + m)
        for (i in 0 until n) { sel[i] = selections[i]; may[i] = mayRetainStreamFlags[i]; st[i] = streams[i] }
        for (a in 0 until m) {
            val nova = if (querOcultas) selOcultas[a] ?: FixedTrackSelection(grupos.get(gruposAudio[a]), 0) else null
            sel[n + a] = nova
            may[n + a] = nova != null && nova === selOcultas[a]
            st[n + a] = streamsOcultas[a]
        }
        val r = filho.selectTracks(sel, may, st, rf, positionUs)
        for (i in 0 until n) { streams[i] = st[i]; streamResetFlags[i] = rf[i] }
        val mapa = HashMap<Int, SampleStream>()
        for (a in 0 until m) {
            selOcultas[a] = if (st[n + a] != null) sel[n + a] else null
            streamsOcultas[a] = st[n + a]
            st[n + a]?.let { mapa[idsOcultas[a]] = it }
        }
        s.ocultas = mapa
        return r
    }

    override fun discardBuffer(positionUs: Long, toKeyframe: Boolean) {
        // Hidden tracks nobody reads are skipped to the playback position, so their samples are discarded
        // as a disabled track's would be (an enabled track keeps everything from its read position).
        val emUso = s.ocultaEmUso
        for (a in streamsOcultas.indices) {
            val st = streamsOcultas[a] ?: continue
            if (idsOcultas[a] == emUso) continue
            try { st.skipData(positionUs) } catch (_: Exception) { }
        }
        filho.discardBuffer(positionUs, toKeyframe)
    }
    override fun readDiscontinuity(): Long = filho.readDiscontinuity()
    override fun seekToUs(positionUs: Long): Long = filho.seekToUs(positionUs)
    override fun getAdjustedSeekPositionUs(positionUs: Long, seekParameters: SeekParameters): Long =
        filho.getAdjustedSeekPositionUs(positionUs, seekParameters)
    override fun getBufferedPositionUs(): Long = filho.getBufferedPositionUs()
    override fun getNextLoadPositionUs(): Long = filho.getNextLoadPositionUs()
    override fun continueLoading(loadingInfo: LoadingInfo): Boolean = filho.continueLoading(loadingInfo)
    override fun isLoading(): Boolean = filho.isLoading()
    override fun reevaluateBuffer(positionUs: Long) = filho.reevaluateBuffer(positionUs)
}

// ---------------------------------------------------------------------------
// The donor (child 1): sample times mapped onto the file's timeline.

private class DoadorMapeada(fonte: MediaSource, private val s: DoadorSessao) : WrappingMediaSource(fonte) {
    override fun createPeriod(id: MediaSource.MediaPeriodId, allocator: Allocator, startPositionUs: Long): MediaPeriod =
        DoadorPeriodo(mediaSource.createPeriod(id, allocator, 0L), s)
    override fun releasePeriod(mediaPeriod: MediaPeriod) {
        mediaSource.releasePeriod((mediaPeriod as DoadorPeriodo).filho)
    }
    override fun onChildSourceInfoRefreshed(newTimeline: Timeline) { refreshSourceInfo(newTimeline) }
    // A donor source error never fails playback (the period reports it to C instead).
    override fun maybeThrowSourceInfoRefreshError() {
        try { super.maybeThrowSourceInfoRefreshError() } catch (e: IOException) { s.falha(e) }
    }
}

private class DoadorPeriodo(val filho: MediaPeriod, val s: DoadorSessao) : MediaPeriod, MediaPeriod.Callback {
    companion object {
        private const val TAG = "nuvio-doador"
        // Donor header not read by then: playback goes on without it (C hears event 3).
        private const val PRAZO_PREPARO_MS = 25_000L
    }
    private var cb: MediaPeriod.Callback? = null
    private var preparado = false
    private var desistiu = false
    private var prepararEm = 0L
    private var stream: DoadorStream? = null
    /** The stretch the donor child is positioned for (-1: no donor audio ahead, the child idles). */
    var trechoDoador = 0
    /** File time of the last select/seek (the stream's restart point). */
    var posicaoUs = 0L

    override fun prepare(callback: MediaPeriod.Callback, positionUs: Long) {
        cb = callback
        prepararEm = SystemClock.elapsedRealtime()
        posicaoUs = positionUs
        filho.prepare(this, 0L)
    }

    override fun onPrepared(mediaPeriod: MediaPeriod) {
        if (desistiu) return
        preparado = true
        val g = filho.getTrackGroups()
        Log.i(TAG, "[doador] android: donor prepared, ${g.length} audio track(s) ${s.mapa}")
        s.avisar(1, g.length, 0L, "")
        cb?.onPrepared(this)
    }

    override fun onContinueLoadingRequested(source: MediaPeriod) { cb?.onContinueLoadingRequested(this) }

    fun falhar(e: Throwable) {
        Log.w(TAG, "[doador] android: donor failed: ${e.javaClass.simpleName}")
        s.falha(e)
        if (!preparado) {
            preparado = true
            desistiu = true
            cb?.onPrepared(this)
        }
    }

    override fun maybeThrowPrepareError() {
        if (desistiu || s.falhou) return
        try { filho.maybeThrowPrepareError() } catch (e: IOException) { falhar(e); return }
        if (!preparado && SystemClock.elapsedRealtime() - prepararEm > PRAZO_PREPARO_MS)
            falhar(DoadorHttp.Erro("donor header not read in ${PRAZO_PREPARO_MS / 1000} s"))
    }

    override fun getTrackGroups(): TrackGroupArray = if (desistiu) TrackGroupArray.EMPTY else filho.getTrackGroups()

    /** Places the donor for file time t: its stretch, and the donor time to read from. */
    private fun posicionar(tUs: Long): Long {
        val b = s.mapa.busca(tUs)
        trechoDoador = b.doador
        posicaoUs = tUs
        return b.doadorUs.coerceAtLeast(0L)
    }

    override fun selectTracks(selections: Array<ExoTrackSelection?>, mayRetainStreamFlags: BooleanArray,
                              streams: Array<SampleStream?>, streamResetFlags: BooleanArray, positionUs: Long): Long {
        if (desistiu) {
            for (i in streams.indices) streams[i] = null
            return positionUs
        }
        val filhos = arrayOfNulls<SampleStream>(streams.size)
        for (i in streams.indices) filhos[i] = (streams[i] as? DoadorStream)?.filho ?: streams[i]
        val td = posicionar(positionUs)
        filho.selectTracks(selections, mayRetainStreamFlags, filhos, streamResetFlags, td)
        var novo: DoadorStream? = null
        for (i in streams.indices) {
            val f = filhos[i]
            if (f == null) { streams[i] = null; continue }
            val atual = streams[i] as? DoadorStream
            val d = if (atual != null && atual.filho === f) atual else DoadorStream(f, this)
            if (d !== atual || streamResetFlags[i]) d.reiniciar(positionUs)
            streams[i] = d
            novo = d
        }
        stream = novo
        // The positions the children were selected at must match (MergingMediaPeriod): always the file's.
        return positionUs
    }

    override fun seekToUs(positionUs: Long): Long {
        if (desistiu) return positionUs
        val td = posicionar(positionUs)
        if (trechoDoador >= 0) filho.seekToUs(td)
        stream?.reiniciar(positionUs)
        return positionUs
    }

    /** The stream left a stretch and needs the donor elsewhere (a cut, another offset). */
    fun buscarDoador(tdUs: Long) {
        Log.i(TAG, "[doador] android: donor repositioned to ${tdUs / 1000} ms for stretch $trechoDoador")
        filho.seekToUs(tdUs.coerceAtLeast(0L))
    }

    private fun mapear(tdUs: Long): Long {
        val l = trechoDoador
        if (tdUs == C.TIME_END_OF_SOURCE || tdUs == C.TIME_UNSET || l < 0) return C.TIME_END_OF_SOURCE
        return s.mapa.arquivoUs(tdUs, l.coerceAtMost(s.mapa.n - 1))
    }

    override fun discardBuffer(positionUs: Long, toKeyframe: Boolean) {
        if (desistiu) return
        val l = trechoDoador
        if (l < 0) return
        // Discards stop at the child's read position, so mapping with the donor's stretch is safe.
        filho.discardBuffer(s.mapa.doadorUs(positionUs, l.coerceAtMost(s.mapa.n - 1)).coerceAtLeast(0L), toKeyframe)
    }

    override fun readDiscontinuity(): Long {
        if (!desistiu) filho.readDiscontinuity()   // donor jumps are handled by the stream
        return C.TIME_UNSET
    }

    override fun getAdjustedSeekPositionUs(positionUs: Long, seekParameters: SeekParameters): Long = positionUs

    override fun getBufferedPositionUs(): Long {
        if (desistiu || s.falhou) return C.TIME_END_OF_SOURCE
        return mapear(filho.getBufferedPositionUs())
    }

    override fun getNextLoadPositionUs(): Long {
        if (desistiu || s.falhou) return C.TIME_END_OF_SOURCE
        return mapear(filho.getNextLoadPositionUs())
    }

    override fun continueLoading(loadingInfo: LoadingInfo): Boolean {
        if (desistiu || s.falhou || trechoDoador < 0) return false
        return filho.continueLoading(loadingInfo)
    }

    override fun isLoading(): Boolean = !desistiu && !s.falhou && filho.isLoading()

    override fun reevaluateBuffer(positionUs: Long) {
        if (desistiu || s.falhou || trechoDoador < 0) return
        filho.reevaluateBuffer(s.mapa.doadorUs(positionUs, trechoDoador.coerceAtMost(s.mapa.n - 1)).coerceAtLeast(0L))
    }
}

/**
 * The audio the renderer reads while the donor group is selected: donor samples with mapped times in
 * donor stretches, the file's own (hidden) track in follow stretches, nothing in silence (Part A's
 * renderer fills the gap). A change of source is announced as a format change.
 */
private class DoadorStream(val filho: SampleStream, private val per: DoadorPeriodo) : SampleStream {
    private val s = per.s
    private var cur = 0
    private var versao = -1
    private var mapa = s.mapa
    private var fonte: SampleStream? = null      // whose format the renderer has
    private var ultimoT = Long.MIN_VALUE

    fun reiniciar(posUs: Long) {
        mapa = s.mapa
        versao = s.versao
        cur = mapa.trecho(posUs)
        ultimoT = Long.MIN_VALUE
    }

    private fun conferirMapa() {
        if (versao == s.versao) return
        // A new map without a seek (an audio refine): the next samples carry it.
        val de = if (ultimoT == Long.MIN_VALUE) per.posicaoUs else ultimoT + 1
        mapa = s.mapa
        versao = s.versao
        cur = mapa.trecho(de)
        val l = mapa.proximoDoador(cur)
        if (l != per.trechoDoador) {
            per.trechoDoador = l
            if (l >= 0) per.buscarDoador(mapa.inicioDoadorUs(l, de))
        }
    }

    private fun origemAtual(): Int = if (s.falhou) DoaMapa.ARQUIVO else mapa.origem[cur]

    private fun fonteDe(origem: Int): SampleStream? = when {
        s.falhou -> s.ocultaQualquer(mapa.arqId)
        origem == DoaMapa.DOADOR -> filho
        origem == DoaMapa.ARQUIVO -> s.oculta(mapa.arqId)
        else -> null
    }

    /** Stretch over: move to [prox], placing the donor for the next donor stretch.
     *  true = the donor child was moved (skip or seek): a sample already read is stale. */
    private fun avancar(prox: Int): Boolean {
        val de = per.trechoDoador
        cur = prox
        val l = mapa.proximoDoador(cur)
        if (l == de) return false
        per.trechoDoador = l
        if (l < 0) return false
        val salto = if (de in 0 until mapa.n && mapa.origem[de] == DoaMapa.DOADOR) mapa.saltoUs(de, l) else Long.MIN_VALUE
        if (salto == 0L) return false
        val alvo = mapa.inicioDoadorUs(l, mapa.iniUs[l])
        if (salto in 1..DoaMapa.PULO_LEITURA_US) {
            // Short forward jump: skip what is buffered; the rest is read and dropped (before the stretch).
            try { filho.skipData(alvo) } catch (_: Exception) { }
            return true
        }
        per.buscarDoador(alvo)
        return true
    }

    private fun fimDeStream(buf: DecoderInputBuffer): Int {
        buf.clear()
        buf.addFlag(C.BUFFER_FLAG_END_OF_STREAM)
        return C.RESULT_BUFFER_READ
    }

    override fun readData(formatHolder: FormatHolder, buffer: DecoderInputBuffer, readFlags: Int): Int {
        conferirMapa()
        val espiar = readFlags and SampleStream.FLAG_PEEK != 0
        repeat(256) {
            val origem = origemAtual()
            val src = fonteDe(origem)
            if (src == null) {
                if (s.falhou) return fimDeStream(buffer)
                if (cur + 1 >= mapa.n) return fimDeStream(buffer)
                if (espiar) return C.RESULT_NOTHING_READ
                avancar(cur + 1)
                return@repeat
            }
            if (src !== fonte) {
                // New source: the renderer gets its format first (codec/rate change, decoder reinit).
                val r = src.readData(formatHolder, buffer, readFlags or SampleStream.FLAG_REQUIRE_FORMAT)
                if (r == C.RESULT_FORMAT_READ && !espiar) {
                    fonte = src
                    s.ocultaEmUso = if (src === filho) Int.MIN_VALUE else DoadorFonte.idContainer(formatHolder.format?.id)
                }
                return r
            }
            val r = src.readData(formatHolder, buffer, readFlags)
            if (r != C.RESULT_BUFFER_READ || buffer.isEndOfStream) return r
            val doador = src === filho
            val t = if (doador) mapa.arquivoUs(buffer.timeUs, cur) else buffer.timeUs
            if (espiar) { buffer.timeUs = t; return r }
            if (s.falhou) {
                if (t <= ultimoT) { buffer.clear(); return@repeat }
                ultimoT = t
                return r
            }
            when (mapa.classificar(t, cur)) {
                DoaMapa.ANTES -> { buffer.clear(); return@repeat }
                DoaMapa.DEPOIS -> {
                    // Past the stretch. When the next one reads on from the same source (continuous offset,
                    // follow to follow) the sample is kept with the new mapping; otherwise it is dropped
                    // (at most one frame at a cut).
                    val bruto = buffer.timeUs
                    val moveu = avancar(cur + 1)
                    if (!moveu && fonteDe(origemAtual()) === src) {
                        val t2 = if (doador) mapa.arquivoUs(bruto, cur) else bruto
                        if (mapa.classificar(t2, cur) == DoaMapa.EMITIR && t2 > ultimoT) {
                            ultimoT = t2
                            buffer.timeUs = t2
                            if (doador) s.primeira(t2)
                            return r
                        }
                    }
                    buffer.clear()
                    return@repeat
                }
                else -> {
                    if (t <= ultimoT) { buffer.clear(); return@repeat }   // timestamps never go back
                    ultimoT = t
                    buffer.timeUs = t
                    if (doador) s.primeira(t)
                    return r
                }
            }
        }
        return C.RESULT_NOTHING_READ
    }

    override fun isReady(): Boolean {
        val src = fonteDe(origemAtual()) ?: return true
        return src.isReady()
    }

    override fun maybeThrowError() {
        if (s.falhou) return
        try { filho.maybeThrowError() } catch (e: IOException) { per.falhar(e) }
    }

    override fun skipData(positionUs: Long): Int {
        val origem = origemAtual()
        val src = fonteDe(origem) ?: return 0
        val alvo = if (src === filho) mapa.doadorUs(positionUs, cur).coerceAtLeast(0L) else positionUs
        return src.skipData(alvo)
    }
}
