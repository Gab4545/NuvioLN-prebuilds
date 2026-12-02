package space.nuvio.nativelegacy

import android.net.Uri
import androidx.media3.extractor.DefaultExtractorsFactory
import androidx.media3.extractor.Extractor
import androidx.media3.extractor.ExtractorsFactory
import androidx.media3.extractor.mkv.MatroskaExtractor
import androidx.media3.extractor.text.DefaultSubtitleParserFactory
import androidx.media3.extractor.text.SubtitleParser

// Extratores da sessao do player. Quando o ParaleloDataSource ja viu o
// servidor ignorar Range (SessaoSemRange), o MKV abre com
// FLAG_DISABLE_SEEK_FOR_CUES: toca do inicio, sem seek, em vez de pedir a
// posicao do Cues no fim do arquivo (o que baixaria o arquivo inteiro ate la).
//
// O Media3 chama createExtractors DEPOIS do primeiro open() da carga
// (ProgressiveMediaPeriod: open, depois progressiveMediaExtractor.init), entao a
// marca da primeira resposta ja vale para o extrator dessa mesma carga.
//
// O DefaultMediaSourceFactory configura o parser de legendas pela interface;
// tudo e repassado aos dois conjuntos para que so o flag do MKV mude.
//
// O MKV e o nosso (space.nuvio.nativelegacy.mkv, copia do 1.8.0): faixas com
// zlib (ContentCompAlgo 0, audio e legenda) tocam, e MKV sem Cues ganha seek
// por busca binaria nos Clusters (como no Tizen), salvo sem Range.
class ExtratoresSemRange(private val semRange: SessaoSemRange) : ExtractorsFactory {
    private val normal = DefaultExtractorsFactory()
    private val semCues = DefaultExtractorsFactory()
        .setMatroskaExtractorFlags(MatroskaExtractor.FLAG_DISABLE_SEEK_FOR_CUES)
    // What DefaultExtractorsFactory would give its MatroskaExtractor (1.8.0 defaults).
    private var legendas: SubtitleParser.Factory = DefaultSubtitleParserFactory()
    private var transcodificar = true

    private fun atual(): ExtractorsFactory = if (semRange.visto) semCues else normal

    private fun nossoMkv(lista: Array<Extractor>): Array<Extractor> {
        val flags = (if (semRange.visto) MatroskaExtractor.FLAG_DISABLE_SEEK_FOR_CUES else 0) or
            (if (transcodificar) 0 else MatroskaExtractor.FLAG_EMIT_RAW_SUBTITLE_DATA)
        return Array(lista.size) { i ->
            if (lista[i] is MatroskaExtractor) space.nuvio.nativelegacy.mkv.MatroskaExtractor(legendas, flags)
            else lista[i]
        }
    }

    override fun createExtractors(): Array<Extractor> = nossoMkv(atual().createExtractors())

    override fun createExtractors(uri: Uri, responseHeaders: Map<String, List<String>>): Array<Extractor> =
        nossoMkv(atual().createExtractors(uri, responseHeaders))

    override fun setSubtitleParserFactory(subtitleParserFactory: SubtitleParser.Factory): ExtractorsFactory {
        legendas = subtitleParserFactory
        normal.setSubtitleParserFactory(subtitleParserFactory)
        semCues.setSubtitleParserFactory(subtitleParserFactory)
        return this
    }

    @Suppress("OVERRIDE_DEPRECATION")
    override fun experimentalSetTextTrackTranscodingEnabled(textTrackTranscodingEnabled: Boolean): ExtractorsFactory {
        transcodificar = textTrackTranscodingEnabled
        @Suppress("DEPRECATION")
        normal.experimentalSetTextTrackTranscodingEnabled(textTrackTranscodingEnabled)
        @Suppress("DEPRECATION")
        semCues.experimentalSetTextTrackTranscodingEnabled(textTrackTranscodingEnabled)
        return this
    }

    override fun experimentalSetCodecsToParseWithinGopSampleDependencies(codecsToParseWithinGopSampleDependencies: Int): ExtractorsFactory {
        normal.experimentalSetCodecsToParseWithinGopSampleDependencies(codecsToParseWithinGopSampleDependencies)
        semCues.experimentalSetCodecsToParseWithinGopSampleDependencies(codecsToParseWithinGopSampleDependencies)
        return this
    }
}
