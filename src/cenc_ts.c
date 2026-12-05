// CENC fMP4 -> MPEG-TS for the Live TV proxy. See cenc_ts.h.
#include "cenc_ts.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int cencts_kid(const unsigned char *init, size_t n, unsigned char kid[16]) {
  // 'tenc' full box: size(4) 'tenc'(4) version/flags(4) reserved(1)
  // pattern-or-reserved(1) isProtected(1) ivSize(1) KID(16) [...]
  for (size_t i = 4; init && i + 28 <= n; i++) {
    if (memcmp(init + i, "tenc", 4)) continue;
    unsigned long sz = (unsigned long)init[i - 4] << 24 | (unsigned long)init[i - 3] << 16 |
                       (unsigned long)init[i - 2] << 8 | init[i - 1];
    if (sz < 32 || i - 4 + sz > n) continue;
    memcpy(kid, init + i + 12, 16);
    return 1;
  }
  return 0;
}

#ifndef NV_DTS_FFMPEG

int cencts_disponivel(void) { return 0; }
CencTs *cencts_abrir(const unsigned char *initV, size_t nV, const unsigned char *initA, size_t nA,
                     const ClearKeys *ck, CencTsSaida saida, void *u, char *motivo, size_t nm) {
  (void)initV; (void)nV; (void)initA; (void)nA; (void)ck; (void)saida; (void)u;
  if (motivo && nm) snprintf(motivo, nm, "build sem FFmpeg");
  return NULL;
}
int cencts_trocar_init(CencTs *c, int t, const unsigned char *i, size_t n) { (void)c; (void)t; (void)i; (void)n; return -1; }
int cencts_segmento(CencTs *c, int t, const unsigned char *s, size_t n) { (void)c; (void)t; (void)s; (void)n; return -1; }
void cencts_descrever(const CencTs *c, char *d, size_t n) { (void)c; if (n) d[0] = 0; }
const char *cencts_erro(const CencTs *c) { (void)c; return "build sem FFmpeg"; }
long cencts_cifrados(const CencTs *c) { (void)c; return 0; }
long cencts_fora_de_ordem(const CencTs *c) { (void)c; return 0; }
void cencts_fechar(CencTs *c) { (void)c; }

#else

#include <libavformat/avformat.h>
#include <libavutil/log.h>
#include <libavutil/mathematics.h>
#include <libavutil/mem.h>

#define CT_SAIDAS 8          // output streams (video + audio, a muxed rendition may carry more)
#define CT_ENTRADAS 8        // streams in one init segment
#define CT_BUF_ENTRADA 32768
#define CT_BUF_SAIDA (188 * 56)

typedef struct {
  unsigned char *init;
  size_t nInit;
  unsigned char kid[16], key[16];
  int temKid, temChave, chavePorKid;
  int mapa[CT_ENTRADAS];     // input stream -> output stream (-1 skipped)
  int nEntradas;
} CtTrilha;

struct CencTs {
  AVFormatContext *o;
  AVPacket *pkt;
  CtTrilha t[2];
  int nTrilhas, cabecalho;
  // AAC goes to the muxer already in ADTS (the LG FFmpeg has no adts muxer,
  // the one mpegtsenc would use to wrap raw AAC): profile, rate index, channels.
  int adts[CT_SAIDAS], adtsPerfil[CT_SAIDAS], adtsTaxa[CT_SAIDAS], adtsCanais[CT_SAIDAS];
  int video[CT_SAIDAS];
  int64_t ultimoDts[CT_SAIDAS];
  int64_t primeiroVideo;     // first video dts in 1/90000, AV_NOPTS_VALUE before it
  ClearKeys ck;
  CencTsSaida saida;
  void *u;
  long cifrados, foraDeOrdem;
  char erro[160];
};

typedef struct { const unsigned char *b; size_t n, pos; } CtMem;

static int ctLer(void *u, uint8_t *buf, int k) {
  CtMem *m = u;
  size_t r = m->n - m->pos;
  if (!r) return AVERROR_EOF;
  if ((size_t)k < r) r = (size_t)k;
  memcpy(buf, m->b + m->pos, r);
  m->pos += r;
  return (int)r;
}

static int64_t ctBuscar(void *u, int64_t off, int whence) {
  CtMem *m = u;
  int64_t p;
  if (whence & AVSEEK_SIZE) return (int64_t)m->n;
  whence &= ~AVSEEK_FORCE;
  if (whence == SEEK_SET) p = off;
  else if (whence == SEEK_CUR) p = (int64_t)m->pos + off;
  else if (whence == SEEK_END) p = (int64_t)m->n + off;
  else return -1;
  if (p < 0 || p > (int64_t)m->n) return -1;
  m->pos = (size_t)p;
  return p;
}

static int ctEscrever(void *u, const uint8_t *b, int n) {
  CencTs *c = u;
  if (n <= 0) return 0;
  return c->saida(c->u, b, (size_t)n) ? n : AVERROR(EPIPE);
}

static void ctFecharEntrada(AVFormatContext **ic, AVIOContext **pb) {
  avformat_close_input(ic);
  if (*pb) { av_freep(&(*pb)->buffer); avio_context_free(pb); }
}

// The mov demuxer over memory. `key` NULL for clear tracks.
static int ctAbrirEntrada(AVFormatContext **ic, AVIOContext **pb, CtMem *m, const unsigned char *key) {
  unsigned char *buf = av_malloc(CT_BUF_ENTRADA);
  AVDictionary *op = NULL;
  int r;
  *ic = NULL; *pb = NULL;
  if (!buf) return AVERROR(ENOMEM);
  *pb = avio_alloc_context(buf, CT_BUF_ENTRADA, 0, m, ctLer, NULL, ctBuscar);
  if (!*pb) { av_free(buf); return AVERROR(ENOMEM); }
  *ic = avformat_alloc_context();
  if (!*ic) { ctFecharEntrada(ic, pb); return AVERROR(ENOMEM); }
  (*ic)->pb = *pb;
  (*ic)->flags |= AVFMT_FLAG_CUSTOM_IO;
  if (key) {
    char h[33];
    clearkey_hex(key, h);
    av_dict_set(&op, "decryption_key", h, 0);
  }
  r = avformat_open_input(ic, "nvcenc.mp4", av_find_input_format("mov"), &op);
  av_dict_free(&op);
  if (r < 0) ctFecharEntrada(ic, pb);
  return r;
}

static void ctChave(CtTrilha *t, const ClearKeys *ck) {
  const unsigned char *k;
  t->temKid = cencts_kid(t->init, t->nInit, t->kid);
  t->temChave = t->chavePorKid = 0;
  if (!t->temKid) return;   // clear track
  k = clearkey_achar(ck, t->kid);
  if (k) t->chavePorKid = 1;
  else if (ck && ck->n == 1) k = ck->p[0].key;   // one pair: the add-on's only key
  if (k) { memcpy(t->key, k, 16); t->temChave = 1; }
}

// An init segment has no samples, so sample-encryption boxes in its sample
// table are empty leftovers (FFmpeg's own fragmented muxer writes them); the
// mov demuxer refuses an empty 'saiz' there. Renamed to 'free', same size.
static void ctLimparInit(unsigned char *b, size_t n) {
  static const char *const T[] = { "senc", "saiz", "saio" };
  for (size_t i = 4; i + 4 <= n; i++)
    for (int k = 0; k < 3; k++) {
      unsigned long sz;
      if (memcmp(b + i, T[k], 4)) continue;
      sz = (unsigned long)b[i - 4] << 24 | (unsigned long)b[i - 3] << 16 | (unsigned long)b[i - 2] << 8 | b[i - 1];
      if (sz >= 8 && i - 4 + sz <= n) memcpy(b + i, "free", 4);
    }
}

static int ctGuardarInit(CtTrilha *t, const unsigned char *init, size_t n) {
  unsigned char *b = malloc(n);
  if (!b) return 0;
  memcpy(b, init, n);
  ctLimparInit(b, n);
  free(t->init);
  t->init = b; t->nInit = n;
  return 1;
}

int cencts_disponivel(void) {
  return av_find_input_format("mov") && av_guess_format("mpegts", NULL, NULL);
}

// AudioSpecificConfig -> ADTS fields. HE-AAC (5/29, explicit) goes as LC at
// the core rate: the decoder finds SBR/PS implicitly, as in any ADTS stream.
static int ctAsc(const AVCodecParameters *p, int *perfil, int *taxa, int *canais) {
  const unsigned char *e = p->extradata;
  int ot;
  if (!e || p->extradata_size < 2) return 0;
  ot = e[0] >> 3;
  *taxa = (e[0] & 7) << 1 | e[1] >> 7;
  *canais = (e[1] >> 3) & 15;
  if (ot == 5 || ot == 29) ot = 2;
  if (ot < 1 || ot > 4 || *taxa > 12) return 0;
  *perfil = ot - 1;
  return 1;
}

CencTs *cencts_abrir(const unsigned char *initV, size_t nV, const unsigned char *initA, size_t nA,
                     const ClearKeys *ck, CencTsSaida saida, void *u, char *motivo, size_t nm) {
  CencTs *c = calloc(1, sizeof *c);
  const AVOutputFormat *ts = av_guess_format("mpegts", NULL, NULL);
  unsigned char *buf = NULL;
  int r, i;
  if (motivo && nm) motivo[0] = 0;
  if (!c) return NULL;
  // libavformat's INFO lines ("Protocol name not provided", once per segment
  // over custom I/O) would fill the TV log; warnings and errors still pass.
  // Never raises the level another module lowered (dts_engine sets QUIET).
  if (av_log_get_level() > AV_LOG_WARNING) av_log_set_level(AV_LOG_WARNING);
  c->saida = saida; c->u = u; c->primeiroVideo = AV_NOPTS_VALUE;
  if (ck) c->ck = *ck;
  for (i = 0; i < CT_SAIDAS; i++) c->ultimoDts[i] = AV_NOPTS_VALUE;
  if (!ts || !av_find_input_format("mov")) { snprintf(motivo, nm, "FFmpeg sem mov/mpegts"); goto falha; }
  if (avformat_alloc_output_context2(&c->o, ts, NULL, NULL) < 0 || !c->o) { snprintf(motivo, nm, "mpegts"); goto falha; }
  for (int t = 0; t < 2; t++) {
    const unsigned char *init = t ? initA : initV;
    size_t n = t ? nA : nV;
    AVFormatContext *ic;
    AVIOContext *pb;
    CtMem m;
    CtTrilha *tr = &c->t[t];
    if (!init || !n) continue;
    if (!ctGuardarInit(tr, init, n)) { snprintf(motivo, nm, "memoria"); goto falha; }
    m.b = tr->init; m.n = tr->nInit; m.pos = 0;
    ctChave(tr, &c->ck);
    r = ctAbrirEntrada(&ic, &pb, &m, NULL);
    if (r < 0) { snprintf(motivo, nm, "init da trilha %d: %s", t, av_err2str(r)); goto falha; }
    tr->nEntradas = (int)ic->nb_streams < CT_ENTRADAS ? (int)ic->nb_streams : CT_ENTRADAS;
    for (i = 0; i < tr->nEntradas; i++) {
      AVCodecParameters *p = ic->streams[i]->codecpar;
      AVStream *s;
      int k = (int)c->o->nb_streams;
      tr->mapa[i] = -1;
      if (p->codec_type != AVMEDIA_TYPE_VIDEO && p->codec_type != AVMEDIA_TYPE_AUDIO) continue;
      // Video only from the video rendition: an audio rendition's stray video is dropped.
      if (t == 1 && p->codec_type == AVMEDIA_TYPE_VIDEO) continue;
      if (k >= CT_SAIDAS || !(s = avformat_new_stream(c->o, NULL))) continue;
      if (avcodec_parameters_copy(s->codecpar, p) < 0) continue;
      s->codecpar->codec_tag = 0;
      s->time_base = ic->streams[i]->time_base;
      c->video[k] = p->codec_type == AVMEDIA_TYPE_VIDEO;
      if (p->codec_id == AV_CODEC_ID_AAC) {
        if (!ctAsc(p, &c->adtsPerfil[k], &c->adtsTaxa[k], &c->adtsCanais[k])) {
          snprintf(motivo, nm, "AAC sem AudioSpecificConfig utilizavel");
          ctFecharEntrada(&ic, &pb);
          goto falha;
        }
        c->adts[k] = 1;
        av_freep(&s->codecpar->extradata);
        s->codecpar->extradata_size = 0;
      }
      tr->mapa[i] = k;
    }
    ctFecharEntrada(&ic, &pb);
    c->nTrilhas = t + 1;
  }
  if (!c->o->nb_streams) { snprintf(motivo, nm, "nenhuma faixa de video/audio no init"); goto falha; }
  buf = av_malloc(CT_BUF_SAIDA);
  if (!buf || !(c->o->pb = avio_alloc_context(buf, CT_BUF_SAIDA, 1, c, NULL, ctEscrever, NULL))) {
    av_free(buf); snprintf(motivo, nm, "memoria"); goto falha;
  }
  c->o->flags |= AVFMT_FLAG_CUSTOM_IO;
  if ((r = avformat_write_header(c->o, NULL)) < 0) {
    snprintf(motivo, nm, "cabecalho mpegts: %s", av_err2str(r)); goto falha;
  }
  c->cabecalho = 1;
  if (!(c->pkt = av_packet_alloc())) { snprintf(motivo, nm, "memoria"); goto falha; }
  return c;
falha:
  cencts_fechar(c);
  return NULL;
}

int cencts_trocar_init(CencTs *c, int t, const unsigned char *init, size_t n) {
  if (!c || t < 0 || t >= c->nTrilhas || !init || !n) return -1;
  if (!ctGuardarInit(&c->t[t], init, n)) return -1;
  ctChave(&c->t[t], &c->ck);
  return 1;
}

// Prepends the ADTS header to a raw AAC frame. 0 on failure.
static int ctAdts(CencTs *c, int k, AVPacket *pkt) {
  AVPacket *n;
  int tam = pkt->size + 7;
  uint8_t *h;
  if (pkt->size >= 2 && (pkt->data[0] == 0xFF && (pkt->data[1] & 0xF0) == 0xF0)) return 1;
  if (tam > 0x1FFF || !(n = av_packet_alloc())) return 0;
  if (av_new_packet(n, tam) < 0 || av_packet_copy_props(n, pkt) < 0) { av_packet_free(&n); return 0; }
  h = n->data;
  h[0] = 0xFF;
  h[1] = 0xF1;   // MPEG-4, layer 0, no CRC
  h[2] = (uint8_t)(c->adtsPerfil[k] << 6 | c->adtsTaxa[k] << 2 | (c->adtsCanais[k] >> 2 & 1));
  h[3] = (uint8_t)((c->adtsCanais[k] & 3) << 6 | (tam >> 11 & 3));
  h[4] = (uint8_t)(tam >> 3);
  h[5] = (uint8_t)((tam & 7) << 5 | 0x1F);
  h[6] = 0xFC;
  memcpy(h + 7, pkt->data, (size_t)pkt->size);
  n->stream_index = pkt->stream_index;
  av_packet_unref(pkt);
  av_packet_move_ref(pkt, n);
  av_packet_free(&n);
  return 1;
}

int cencts_segmento(CencTs *c, int t, const unsigned char *seg, size_t n) {
  CtTrilha *tr;
  AVFormatContext *ic;
  AVIOContext *pb;
  unsigned char *b;
  CtMem m;
  int r, muxados = 0;
  if (!c || t < 0 || t >= c->nTrilhas || !c->t[t].init) return -1;
  tr = &c->t[t];
  c->erro[0] = 0;
  if (!seg || !n) return 0;
  if (!(b = malloc(tr->nInit + n))) { snprintf(c->erro, sizeof c->erro, "memoria"); return -1; }
  memcpy(b, tr->init, tr->nInit);
  memcpy(b + tr->nInit, seg, n);
  m.b = b; m.n = tr->nInit + n; m.pos = 0;
  r = ctAbrirEntrada(&ic, &pb, &m, tr->temChave ? tr->key : NULL);
  if (r < 0) {
    snprintf(c->erro, sizeof c->erro, "segmento da trilha %d: %s", t, av_err2str(r));
    free(b);
    return 0;   // one bad segment is skipped, not fatal
  }
  while ((r = av_read_frame(ic, c->pkt)) >= 0) {
    AVPacket *p = c->pkt;
    int k = p->stream_index < tr->nEntradas ? tr->mapa[p->stream_index] : -1;
    AVRational tbIn = ic->streams[p->stream_index]->time_base;
    int64_t dts90;
    if (k < 0) { av_packet_unref(p); continue; }
    if (av_packet_get_side_data(p, AV_PKT_DATA_ENCRYPTION_INFO, NULL)) {
      c->cifrados++; av_packet_unref(p); continue;   // encrypted, no key for its KID
    }
    if (p->dts == AV_NOPTS_VALUE) p->dts = p->pts;
    if (p->dts == AV_NOPTS_VALUE) { av_packet_unref(p); continue; }
    dts90 = av_rescale_q(p->dts, tbIn, (AVRational){ 1, 90000 });
    if (c->video[k]) {
      if (c->primeiroVideo == AV_NOPTS_VALUE) c->primeiroVideo = dts90;
    } else if (c->nTrilhas > 1 || c->o->nb_streams > 1) {
      // Audio from before the first picture (the two renditions start at
      // their own live edge) would hold the TS start back: dropped.
      int temVideo = 0;
      for (unsigned i = 0; i < c->o->nb_streams; i++) temVideo |= c->video[i];
      if (temVideo && (c->primeiroVideo == AV_NOPTS_VALUE || dts90 < c->primeiroVideo)) {
        av_packet_unref(p); continue;
      }
    }
    av_packet_rescale_ts(p, tbIn, c->o->streams[k]->time_base);
    if (c->ultimoDts[k] != AV_NOPTS_VALUE && p->dts <= c->ultimoDts[k]) {
      c->foraDeOrdem++; av_packet_unref(p); continue;   // a segment seen twice, or a rewind
    }
    c->ultimoDts[k] = p->dts;
    p->stream_index = k;
    p->pos = -1;
    if (c->adts[k] && !ctAdts(c, k, p)) { av_packet_unref(p); continue; }
    r = av_interleaved_write_frame(c->o, p);
    if (r < 0) {
      snprintf(c->erro, sizeof c->erro, "mux: %s", av_err2str(r));
      ctFecharEntrada(&ic, &pb);
      free(b);
      return r == AVERROR(EPIPE) ? -2 : -1;
    }
    muxados++;
  }
  if (r != AVERROR_EOF && r < 0) snprintf(c->erro, sizeof c->erro, "leitura: %s", av_err2str(r));
  ctFecharEntrada(&ic, &pb);
  free(b);
  avio_flush(c->o->pb);
  return muxados;
}

void cencts_descrever(const CencTs *c, char *dst, size_t n) {
  size_t u = 0;
  if (!n) return;
  dst[0] = 0;
  for (int t = 0; c && t < c->nTrilhas; t++) {
    const CtTrilha *tr = &c->t[t];
    char kid[33] = "";
    if (tr->temKid) clearkey_hex(tr->kid, kid);
    for (int i = 0; i < tr->nEntradas && u + 8 < n; i++) {
      int k = tr->mapa[i];
      const AVCodecParameters *p;
      if (k < 0) continue;
      p = c->o->streams[k]->codecpar;
      if (p->codec_type == AVMEDIA_TYPE_VIDEO)
        u += (size_t)snprintf(dst + u, n - u, "%svideo %s %dx%d", u ? " | " : "", avcodec_get_name(p->codec_id),
                              p->width, p->height);
      else
        u += (size_t)snprintf(dst + u, n - u, "%saudio %s %d Hz %dch", u ? " | " : "", avcodec_get_name(p->codec_id),
                              p->sample_rate, p->ch_layout.nb_channels);
      if (u + 8 >= n) break;
      u += (size_t)snprintf(dst + u, n - u, " (trilha %d, %s%.8s %s)", t, tr->temKid ? "kid=" : "em claro",
                            kid, !tr->temKid ? "" : !tr->temChave ? "SEM CHAVE" :
                            tr->chavePorKid ? "chave ok" : "chave unica, kid diferente");
    }
  }
}

const char *cencts_erro(const CencTs *c) { return c && c->erro[0] ? c->erro : ""; }
long cencts_cifrados(const CencTs *c) { return c ? c->cifrados : 0; }
long cencts_fora_de_ordem(const CencTs *c) { return c ? c->foraDeOrdem : 0; }

void cencts_fechar(CencTs *c) {
  if (!c) return;
  if (c->o) {
    if (c->cabecalho) av_write_trailer(c->o);
    if (c->o->pb) { av_freep(&c->o->pb->buffer); avio_context_free(&c->o->pb); }
    avformat_free_context(c->o);
  }
  av_packet_free(&c->pkt);
  free(c->t[0].init);
  free(c->t[1].init);
  free(c);
}

#endif
