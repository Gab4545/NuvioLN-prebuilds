// AUDIO FROM ANOTHER SOURCE on the Android .apk (donor, owner 01/12/2026): see
// doador_android.h. A diff of the Samsung engine (doador_tpk.c, owner 15/11):
// its session, track choice, subtitle indexes, the donor check, the audio
// match, the edit map, the follow and the health are Tizen's, kept as they
// are; its local HTTP server, master playlist, audio segments and AC3/FLAC
// conversion are gone (Media3 plays the file and the donor as one merged
// source, the FFmpeg renderer converts), and what the server applied per
// segment goes to Kotlin as a mapping (DoaAndMapa) through the hooks.
#include "doador_tpk.h"
#include "doador_android.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>
#include <math.h>

#if defined(NV_ANDROID) && defined(NV_MINI_FFMPEG)
// ---- which audio the match compares (pure, doador_tpk.h; copied from doador_tpk.c,
// which builds to nothing on Android) ----------------------------------------------
static int mcCasa(int (*casa)(const char *, const char *), const char *a, const char *b) {
  if (!a[0] || !b[0]) return 0;
  return casa ? casa(a, b) || casa(b, a) : !strcasecmp(a, b);
}
// The first usable track of source `fonte` in language l (`pref` first when it is one).
static int mcAchar(const DoaMatchFaixa *fx, int n, int fonte, const char *l, int pref, int (*casa)(const char *, const char *)) {
  int i;
  if (!l || !l[0]) return -1;
  if (pref >= 0 && pref < n && fx[pref].fonte == fonte && fx[pref].ok && mcCasa(casa, fx[pref].lingua, l)) return pref;
  for (i = 0; i < n; i++) if (fx[i].fonte == fonte && fx[i].ok && mcCasa(casa, fx[i].lingua, l)) return i;
  return -1;
}
int doa_match_escolher(const DoaMatchFaixa *fx, int n, int tocando, const char *orig, const char *pLingua, const char *pCodec,
                       int pCanais, int leve, int (*casa)(const char *, const char *), DoaMatchEscolha *o) {
  const DoaMatchFaixa *d;
  int i, j, f;
  memset(o, 0, sizeof *o);
  o->siA = o->siA2 = o->siD = -1;
  if (!fx || tocando < 0 || tocando >= n || fx[tocando].fonte != 1) return 0;
  d = &fx[tocando];
  // 1. Picked by hand (Scan again): that file track, the most like the pick;
  //    the donor's track in its language (the playing one when it is).
  if (pLingua && pLingua[0]) {
    int melhor = -1, mp = -1;
    for (i = 0; i < n; i++) {
      int p;
      if (fx[i].fonte != 0 || !fx[i].ok || !mcCasa(casa, fx[i].lingua, pLingua)) continue;
      p = (pCodec && pCodec[0] && !strcmp(fx[i].codec, pCodec) ? 2 : 0) + (pCanais && fx[i].canais == pCanais ? 1 : 0);
      if (p > mp) { mp = p; melhor = i; }
    }
    if (melhor >= 0) {
      int dd = mcAchar(fx, n, 1, fx[melhor].lingua, tocando, casa);
      o->siA = fx[melhor].si; o->siD = dd >= 0 && dd != tocando ? fx[dd].si : -1; o->como = DOA_MC_PEDIDA;
      snprintf(o->porque, sizeof o->porque, "picked in Scan again: the file's %s %s track %d against the donor's %s track %d%s",
               fx[melhor].lingua, fx[melhor].codec, fx[melhor].si, dd >= 0 ? fx[dd].lingua : d->lingua, dd >= 0 ? fx[dd].si : d->si,
               dd < 0 ? " (two languages)" : "");
      return 1;
    }
  }
  // 2. The original language.
  if (orig && orig[0]) {
    int fo = mcAchar(fx, n, 0, orig, -1, casa), dor = mcAchar(fx, n, 1, orig, tocando, casa);
    if (fo >= 0 && dor >= 0) {
      o->siA = fx[fo].si; o->siD = dor != tocando ? fx[dor].si : -1; o->como = DOA_MC_ORIGINAL;
      snprintf(o->porque, sizeof o->porque, "the original language (%s) on both sides: the file's track %d, the donor's track %d%s", orig,
               fx[fo].si, fx[dor].si, dor != tocando ? " (read from the donor's reads, not the playing one)" : "");
      return 1;
    }
    if (fo >= 0) {
      int sl = mcAchar(fx, n, 0, d->lingua, -1, casa);
      if (sl >= 0 && sl != fo && !leve) {
        o->siA = fx[sl].si; o->siA2 = fx[fo].si; o->como = DOA_MC_DUAS;
        snprintf(o->porque, sizeof o->porque, "the donor has no %s: its %s track against the file's %s track %d AND its %s track %d, scores added",
                 orig, d->lingua, d->lingua, fx[sl].si, fx[fo].lingua, fx[fo].si);
        return 1;
      }
      if (sl >= 0 && sl != fo && leve) {
        o->siA = fx[fo].si; o->como = DOA_MC_ORIG_LEVE;
        snprintf(o->porque, sizeof o->porque, "the donor has no %s; one file track only (older TV or low memory): the original, track %d",
                 orig, fx[fo].si);
        return 1;
      }
      if (sl < 0) {
        // No track in the playing one's language: a shared language first
        // (the same speech), else the original against the playing track.
        for (j = 0; j < n; j++) {
          if (fx[j].fonte != 1 || !fx[j].ok || j == tocando || !fx[j].lingua[0]) continue;
          if ((f = mcAchar(fx, n, 0, fx[j].lingua, -1, casa)) >= 0) {
            o->siA = fx[f].si; o->siD = fx[j].si; o->como = DOA_MC_COMUM;
            snprintf(o->porque, sizeof o->porque, "the file has no %s track: the donor's %s track %d against the file's %s track %d", d->lingua,
                     fx[j].lingua, fx[j].si, fx[f].lingua, fx[f].si);
            return 1;
          }
        }
        o->siA = fx[fo].si; o->como = DOA_MC_OUTRA;
        snprintf(o->porque, sizeof o->porque, "no language in both: the file's original (%s) track %d against the donor's %s (weaker)", orig,
                 fx[fo].si, d->lingua[0] ? d->lingua : "und");
        return 1;
      }
    }
  }
  // 3. As before: the playing track's language, then a shared one, then any.
  if ((f = mcAchar(fx, n, 0, d->lingua, -1, casa)) >= 0) {
    o->siA = fx[f].si; o->como = DOA_MC_LINGUA;
    snprintf(o->porque, sizeof o->porque, "the playing track's language (%s): the file's track %d", d->lingua, fx[f].si);
    return 1;
  }
  for (j = 0; j < n; j++) {
    if (fx[j].fonte != 1 || !fx[j].ok || j == tocando || !fx[j].lingua[0]) continue;
    if ((f = mcAchar(fx, n, 0, fx[j].lingua, -1, casa)) >= 0) {
      o->siA = fx[f].si; o->siD = fx[j].si; o->como = DOA_MC_COMUM;
      snprintf(o->porque, sizeof o->porque, "the file has no %s track: the donor's %s track %d against the file's %s track %d",
               d->lingua[0] ? d->lingua : "und", fx[j].lingua, fx[j].si, fx[f].lingua, fx[f].si);
      return 1;
    }
  }
  for (i = 0; i < n; i++)
    if (fx[i].fonte == 0 && fx[i].ok) {
      o->siA = fx[i].si; o->como = DOA_MC_OUTRA;
      snprintf(o->porque, sizeof o->porque, "no language in both: the file's first track %d (weaker)", fx[i].si);
      return 1;
    }
  return 0;
}
int doa_match_somar(const double *oa, const double *sa, int na, const double *ob, const double *sb, int nb, double tol,
                    double *o, double *media, double *scA, double *scB, int max) {
  double off[16], a[16], b[16];
  int n = 0, i, j, k;
  for (k = 0; k < 2; k++) {
    const double *ox = k ? ob : oa, *sx = k ? sb : sa;
    int nx = k ? nb : na;
    for (i = 0; i < nx; i++) {
      for (j = 0; j < n; j++) if (fabs(off[j] - ox[i]) <= tol) break;
      if (j == n) {
        if (n == 16) continue;
        off[n] = ox[i]; a[n] = b[n] = 0; n++;
      }
      if (k) { if (sx[i] > b[j]) { b[j] = sx[i]; if (sx[i] > a[j]) off[j] = ox[i]; } }
      else if (sx[i] > a[j]) { a[j] = sx[i]; if (sx[i] >= b[j]) off[j] = ox[i]; }
    }
  }
  for (i = 0; i < n && i < max; i++) {
    int m = i;
    for (j = i + 1; j < n; j++) if (a[j] + b[j] > a[m] + b[m]) m = j;
    if (m != i) { double t; t = off[i]; off[i] = off[m]; off[m] = t; t = a[i]; a[i] = a[m]; a[m] = t; t = b[i]; b[i] = b[m]; b[m] = t; }
    o[i] = off[i]; media[i] = (a[i] + b[i]) / 2.0;
    if (scA) scA[i] = a[i];
    if (scB) scB[i] = b[i];
  }
  return n < max ? n : max;
}

#if !defined(NV_MINI_SWR)
// A thumbnail FFmpeg without libswresample (a cache built before the donor):
// no donor on this build.
int  doa_disponivel(void) { return 0; }
int  doa_abrir(const DoaAbrir *o, char *out, size_t n) { (void)o; if (out && n) out[0] = 0; return 0; }
void doa_fechar(void) {}
int  doa_ativo(void) { return 0; }
int  doa_pronto(void) { return 0; }
int  doa_falhou(char *m, size_t n) { if (m && n) m[0] = 0; return 0; }
int  doa_rendicoes(DoaRendicao *out, int max) { (void)out; (void)max; return 0; }
int  doa_rendicao_de(int chave) { (void)chave; return -1; }
void doa_definir_audio(int chave) { (void)chave; }
int  doa_audio(void) { return -1; }
void doa_desloc(int ms) { (void)ms; }
int  doa_desloc_ms(void) { return 0; }
int  doa_estado(char *m, size_t n) { if (m && n) m[0] = 0; return 0; }
void doa_log(void) {}
void doa_definir_casa(int (*casa)(const char *, const char *)) { (void)casa; }
int  doa_diferenca(int *c, int *v, int *p) { (void)c; (void)v; (void)p; return 0; }
int  doa_sondar(const char *u, const char *c, DoaSonda *o, int m) { (void)u; (void)c; (void)o; (void)m; return -1; }
int  doa_preabrir(const char *u, const char *c, int p, char *m, size_t n) { (void)u; (void)c; (void)p; if (m && n) m[0] = 0; return 0; }
void doa_dopasuj(int a) { (void)a; }
int  doa_dopasuj_resultado(DoaDopasuj *o, int *a) { (void)o; (void)a; return 0; }
int  doa_dopasuj_ativo(void) { return 0; }
int  doa_doador_saude(int *l) { if (l) *l = 0; return 0; }
int  doa_seguir_evento(int *ms) { (void)ms; return 0; }
int  doa_pedidos_audio(void) { return 0; }
int  doa_pedidos(void) { return 0; }
int  doa_legendas(int f, DoaLegInfo *o, int m) { (void)f; (void)o; (void)m; return 0; }
int  doa_legenda_tempos(int f, int k, double *t, int m) { (void)f; (void)k; (void)t; (void)m; return 0; }
void doa_aplicar_legendas(double k, double d, double c) { (void)k; (void)d; (void)c; }
void doa_dopasuj_fino(void) {}
void doa_mapa_definir(const DoaMapa *m, double p) { (void)m; (void)p; }
void doa_posicao(double p) { (void)p; }
int  doa_mapa_trecho(double p, double *i, double *f, int *r) { (void)p; (void)i; (void)f; (void)r; return -1; }
void doa_dopasuj_fino_trecho(int t) { (void)t; }
void doa_match_definir(const char *o, const char *l, const char *c, int n, int v) { (void)o; (void)l; (void)c; (void)n; (void)v; }
int  doa_faixas_arquivo(DoaRendicao *out, int max) { (void)out; (void)max; return 0; }
void doa_android_hooks(const DoaAndHooks *h) { (void)h; }
void doa_android_bombear(void) {}
void doa_android_desloc(int ms, int s) { (void)ms; (void)s; }
void doa_android_pacote(int f, int t, int64_t p, const uint8_t *d, int n) { (void)f; (void)t; (void)p; (void)d; (void)n; }
void doa_android_evento(int t, int a, int64_t b, const char *x) { (void)t; (void)a; (void)b; (void)x; }
int  doa_android_quer(void) { return 0; }
#else
#include "../rede.h"
#include "dts_match.inc"
#include <errno.h>
#include <pthread.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <stdatomic.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>

#define TBA_FAIXAS     32
#define TAP_MAX        4096              // the tap's queue: packets
#define TAP_BYTES      (16L << 20)       // ... and bytes (a DTS-HD MA track is ~6 KB a packet)
#define TBA_FONTES     2                 // the playing file, and one donor
// A donor that does not open by then is dropped: the reader retries a dead
// link for ~30 s (expired, not cached), and the player waits for the session.
#define DOADOR_PRAZO_MS 10000

// ---- the ranged reader (src/miniatura.c lerFonte + src/miniatura_motor.c lerIo/seekIo) ----
// Android has no DtsEngine: the two files' headers, their seek index and a
// wide search's capture are read with the thumbnails' mini-FFmpeg over Range
// requests (rede_baixar_trecho64_final). The threads that read call
// rede_lateral(1): on a debrid host the C side's reads share one connection
// (rede.c debridEntrar), so they go one after the other.
#define BLOCO       (256 * 1024)
#define BLOCOS      24                   // read cache: 6 MiB
#define LER_ADIANTE 4                    // up to 1 MiB per range request
#define LER_SEGUIDO 16                   // reading straight on (a wide search's capture): up to 4 MiB
typedef struct { int64_t bloco; int n; unsigned uso; unsigned char *dados; } Bloco;
typedef struct {
  char *url, *cab;
  char final[8192];                    // the address that answered after the add-on's redirects ("" none)
  int cruzou;                          // the redirect left the original origin: no headers
  int64_t total, pos, proxSeq;         // proxSeq: the byte after the last range (a read straight on asks more)
  int adiante;                         // blocks the next range asks for
  volatile int parar;                  // cancelled: the reads and FFmpeg's interrupt see it (PARAR/PARADO;
                                       // rede.c reads it with __atomic_load_n)
  int falhas, status;
  long pedidos; long long lidos;
  Bloco cache[BLOCOS]; unsigned relogio;
  AVIOContext *io;
  AVFormatContext *ic;
} Leitor;
// The stop flag is set by other threads (stop/back, the watchdogs) while the
// reads poll it: atomic accesses (TSan, review 02/12/2026).
#define PARAR(l)  __atomic_store_n(&(l)->parar, 1, __ATOMIC_RELAXED)
#define PARADO(l) __atomic_load_n(&(l)->parar, __ATOMIC_RELAXED)

static double agoraMs(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}
static void dormirL(Leitor *l, int ms) {
  for (; ms > 0 && !PARADO(l); ms -= 50) usleep(50000);
}
static long lerFonte(Leitor *l, int64_t ini, int64_t fim, unsigned char *dst) {
  for (int tent = 0; tent < 3 && !PARADO(l); tent++) {
    long n = 0; int64_t total = -1; int st = 0, cross = 0;
    char fin[8192] = "";
    const char *url = l->final[0] ? l->final : l->url;
    const char *cab = l->final[0] && l->cruzou ? "" : l->cab;
    char *b = rede_baixar_trecho64_final(url, cab, ini, fim, &n, &total, &st, &l->parar, fin, &cross);
    l->status = st;
    if (b && n > 0) {
      if (!l->final[0] && fin[0]) { snprintf(l->final, sizeof l->final, "%s", fin); l->cruzou = cross; }
      if (total > 0) l->total = total;
      long k = n < (long)(fim - ini + 1) ? n : (long)(fim - ini + 1);
      memcpy(dst, b, (size_t)k);
      free(b);
      l->falhas = 0; l->pedidos++; l->lidos += k;
      return k;
    }
    free(b);
    // A CDN link that expired: resolve the original link again.
    if (l->final[0] && (st == 401 || st == 403 || st == 404 || st == 410)) { l->final[0] = 0; continue; }
    if (st == 0) dormirL(l, 500 * (tent + 1));
  }
  l->falhas++;
  return -1;
}
static Bloco *achar(Leitor *l, int64_t b) {
  for (int i = 0; i < BLOCOS; i++) if (l->cache[i].dados && l->cache[i].bloco == b) return &l->cache[i];
  return NULL;
}
static Bloco *vago(Leitor *l) {
  Bloco *v = &l->cache[0];
  for (int i = 0; i < BLOCOS; i++) {
    if (!l->cache[i].dados) return &l->cache[i];
    if (l->cache[i].uso < v->uso) v = &l->cache[i];
  }
  return v;
}
// Bytes read at `ini` (block-aligned) into the cache.
static void guardarBlocos(Leitor *l, int64_t ini, const unsigned char *d, long got) {
  int64_t b0 = ini / BLOCO;
  for (long k = 0; (long)k * BLOCO < got; k++) {
    if (achar(l, b0 + k)) continue;
    int nb = (int)((got - k * (long)BLOCO) < BLOCO ? got - k * (long)BLOCO : BLOCO);
    unsigned char *c = malloc((size_t)nb);
    if (!c) break;
    memcpy(c, d + (size_t)k * BLOCO, (size_t)nb);
    Bloco *v = vago(l);
    free(v->dados);
    *v = (Bloco){ b0 + k, nb, ++l->relogio, c };
  }
}
// Fetch block b plus the following blocks not cached yet, in ONE range
// request: 1 MiB, doubling while the demuxer reads straight on (up to 4 MiB).
static int buscar(Leitor *l, int64_t b) {
  int n = 1;
  if (b * (int64_t)BLOCO == l->proxSeq) l->adiante = l->adiante * 2 > LER_SEGUIDO ? LER_SEGUIDO : l->adiante * 2;
  else l->adiante = LER_ADIANTE;
  while (n < l->adiante && (b + n) * (int64_t)BLOCO < l->total && !achar(l, b + n)) n++;
  int64_t ini = b * (int64_t)BLOCO, fim = (b + n) * (int64_t)BLOCO - 1;
  if (fim >= l->total) fim = l->total - 1;
  size_t tam = (size_t)(fim - ini + 1);
  unsigned char *buf = malloc(tam);
  if (!buf) return -1;
  long got = lerFonte(l, ini, fim, buf);
  if (got <= 0) { free(buf); return -1; }
  guardarBlocos(l, ini, buf, got);
  l->proxSeq = ini + got;
  free(buf);
  return achar(l, b) ? 0 : -1;
}
static int lerIo(void *u, uint8_t *dst, int quer) {
  Leitor *l = u;
  if (PARADO(l)) return AVERROR_EXIT;
  if (l->pos >= l->total) return AVERROR_EOF;
  int64_t b = l->pos / BLOCO;
  Bloco *k = achar(l, b);
  if (!k) { if (buscar(l, b) < 0) return PARADO(l) ? AVERROR_EXIT : AVERROR(EIO); k = achar(l, b); }
  k->uso = ++l->relogio;
  int off = (int)(l->pos - b * BLOCO);
  int n = k->n - off;
  if (n <= 0) return AVERROR_EOF;
  if (n > quer) n = quer;
  memcpy(dst, k->dados + off, (size_t)n);
  l->pos += n;
  return n;
}
static int64_t seekIo(void *u, int64_t off, int whence) {
  Leitor *l = u;
  if (whence & AVSEEK_SIZE) return l->total;
  whence &= ~AVSEEK_FORCE;
  if (whence == SEEK_SET) l->pos = off;
  else if (whence == SEEK_CUR) l->pos += off;
  else if (whence == SEEK_END) l->pos = l->total + off;
  else return -1;
  if (l->pos < 0) l->pos = 0;
  return l->pos;
}
static int interrompido(void *u) { return PARADO((Leitor *)u); }
static Leitor *leitorNovo(const char *url, const char *cab) {
  Leitor *l = calloc(1, sizeof *l);
  if (!l) return NULL;
  l->url = strdup(url ? url : ""); l->cab = strdup(cab ? cab : "");
  l->total = -1; l->proxSeq = -1; l->adiante = LER_ADIANTE;
  if (!l->url || !l->cab) { free(l->url); free(l->cab); free(l); return NULL; }
  return l;
}
// Its connection back (Tizen's dts_engine_release): the cache goes, the
// demuxer and its index stay; a later read is one Range request.
static void leitorSoltarCache(Leitor *l) {
  int i;
  if (!l) return;
  for (i = 0; i < BLOCOS; i++) { free(l->cache[i].dados); l->cache[i].dados = NULL; }
  l->proxSeq = -1;
}
static void leitorFechar(Leitor *l) {
  if (!l) return;
  if (l->ic) avformat_close_input(&l->ic);
  if (l->io) { av_freep(&l->io->buffer); avio_context_free(&l->io); }
  leitorSoltarCache(l);
  free(l->url); free(l->cab);
  free(l);
}
// The demuxer over the reader (Tizen's dts_engine_open_demux on the .tpk:
// Matroska / MP4 header only, no packets probed). 0 ok, -1 (`erro`, no URL).
static int leitorDemux(Leitor *l, char *erro, size_t en) {
  unsigned char *buf;
  AVDictionary *op = NULL;
  int r;
  // The source's size: the first range (the demuxer reads it next anyway).
  { unsigned char *c = malloc((size_t)LER_ADIANTE * BLOCO);
    long got = c ? lerFonte(l, 0, (int64_t)LER_ADIANTE * BLOCO - 1, c) : -1;
    if (got > 0) { guardarBlocos(l, 0, c, got); l->proxSeq = got; }
    free(c);
    if (got <= 0) {
      if (PARADO(l)) snprintf(erro, en, "cancelled");
      else if (l->status) snprintf(erro, en, "did not answer a range (HTTP %d)", l->status);
      else snprintf(erro, en, "did not answer");
      return -1;
    }
    if (l->total <= 0) { snprintf(erro, en, "size unknown"); return -1; } }
  av_log_set_level(AV_LOG_QUIET);
  buf = av_malloc(65536);
  l->io = buf ? avio_alloc_context(buf, 65536, 0, l, lerIo, NULL, seekIo) : NULL;
  l->ic = avformat_alloc_context();
  if (!l->io || !l->ic) { if (!l->io) av_free(buf); snprintf(erro, en, "out of memory"); return -1; }
  l->ic->pb = l->io;
  l->ic->flags |= AVFMT_FLAG_CUSTOM_IO;
  l->ic->interrupt_callback = (AVIOInterruptCB){ interrompido, l };
  av_dict_set(&op, "format_whitelist", "matroska,webm,mov", 0);
  av_dict_set(&op, "probesize", "1048576", 0);
  // The demuxer never opens anything itself (external references in a hostile file).
  av_dict_set(&op, "protocol_whitelist", "none", 0);
  r = avformat_open_input(&l->ic, NULL, NULL, &op);
  av_dict_free(&op);
  if (r < 0) { l->ic = NULL; snprintf(erro, en, PARADO(l) ? "cancelled" : "Container open (%d)", r); return -1; }
  if (l->ic->duration == AV_NOPTS_VALUE || l->ic->duration <= 0) {
    /* MOV fills only the stream durations (the container's comes from
     * find_stream_info, which this path skips because it reads packets). */
    int64_t d = 0;
    for (unsigned i = 0; i < l->ic->nb_streams; i++) {
      AVStream *s = l->ic->streams[i];
      if (s->duration > 0) { int64_t v = av_rescale_q(s->duration, s->time_base, AV_TIME_BASE_Q); if (v > d) d = v; }
    }
    if (d > 0) l->ic->duration = d;
  }
  if (l->ic->duration == AV_NOPTS_VALUE || l->ic->duration <= 0) { snprintf(erro, en, "Finite VOD duration required"); return -1; }
  return 0;
}
// ---- Matroska track numbers (ANDROID) ----
// Tracks are matched with the player's by container track id (Media3's
// Format.id). MP4: FFmpeg's AVStream->id is the tkhd track_ID, as Media3's.
// Matroska: FFmpeg leaves AVStream->id at 0, so the TrackNumber of each
// TrackEntry is read here (Segment > Tracks, before the first Cluster) and
// put on the streams FFmpeg made from them, in the same order and with the
// same skips (a TrackEntry of another type or without a CodecID makes no
// stream). Anything unexpected: the order (stream index + 1, mkvmerge's
// numbering), said in the log.
static int leitorLer(Leitor *l, int64_t pos, unsigned char *dst, int n) {
  int k = 0;
  while (k < n && pos < l->total) {
    int64_t b = pos / BLOCO;
    Bloco *c = achar(l, b);
    int off, m;
    if (!c && (buscar(l, b) < 0 || !(c = achar(l, b)))) return -1;
    off = (int)(pos - b * BLOCO); m = c->n - off;
    if (m <= 0) return -1;
    if (m > n - k) m = n - k;
    memcpy(dst + k, c->dados + off, (size_t)m);
    k += m; pos += m;
  }
  return k == n ? 0 : -1;
}
// An EBML element's id (marker kept) and size at `pos`; returns its data's offset, -1 bad.
static int64_t ebmlCab(Leitor *l, int64_t pos, uint32_t *id, uint64_t *tam) {
  unsigned char b[12];
  int i, n, m;
  int64_t fim = pos + 12 < l->total ? 12 : l->total - pos;
  if (fim < 2 || leitorLer(l, pos, b, (int)fim) < 0) return -1;
  for (n = 1; n <= 4 && !(b[0] & (0x80 >> (n - 1))); n++) {}
  if (n > 4) return -1;
  *id = 0; for (i = 0; i < n; i++) *id = *id << 8 | b[i];
  for (m = 1; m <= 8 && !(b[n] & (0x80 >> (m - 1))); m++) {}
  if (m > 8 || n + m > fim) return -1;
  *tam = b[n] & (0xFF >> m);
  for (i = 1; i < m; i++) *tam = *tam << 8 | b[n + i];
  if (*tam == (1ULL << (7 * m)) - 1) *tam = UINT64_MAX;   // unknown size
  return pos + n + m;
}
static void mkvNumeros(Leitor *l, AVFormatContext *ic) {
  int64_t p, segFim, q;
  uint32_t id;
  uint64_t tam;
  int num[TBA_FAIXAS * 4], tipo[TBA_FAIXAS * 4], nt = 0, i, k = 0, ok = 0;
  if ((p = ebmlCab(l, 0, &id, &tam)) < 0 || id != 0x1A45DFA3 || tam == UINT64_MAX) goto ordem;
  if ((p = ebmlCab(l, p + (int64_t)tam, &id, &tam)) < 0 || id != 0x18538067) goto ordem;
  segFim = tam == UINT64_MAX ? l->total : p + (int64_t)tam;
  while (p < segFim && !ok) {
    if ((q = ebmlCab(l, p, &id, &tam)) < 0 || id == 0x1F43B675 || tam == UINT64_MAX) break;   // a Cluster: no Tracks before it
    if (id == 0x1654AE6B) {   // Tracks
      int64_t e = q, eFim = q + (int64_t)tam;
      while (e < eFim && nt < (int)(sizeof num / sizeof *num)) {
        int64_t d, dFim;
        if ((d = ebmlCab(l, e, &id, &tam)) < 0 || tam == UINT64_MAX) break;
        dFim = d + (int64_t)tam;
        if (id == 0xAE) {   // TrackEntry: TrackNumber, TrackType, CodecID
          int n0 = 0, t0 = 0, cod = 0;
          while (d < dFim) {
            int64_t v;
            if ((v = ebmlCab(l, d, &id, &tam)) < 0 || tam == UINT64_MAX) break;
            if ((id == 0xD7 || id == 0x83) && tam >= 1 && tam <= 8) {
              unsigned char b[8]; uint64_t x = 0; int j;
              if (leitorLer(l, v, b, (int)tam) < 0) break;
              for (j = 0; j < (int)tam; j++) x = x << 8 | b[j];
              if (id == 0xD7) n0 = (int)x; else t0 = (int)x;
            } else if (id == 0x86 && tam > 0) cod = 1;
            d = v + (int64_t)tam;
          }
          if (cod && (t0 == 1 || t0 == 2 || t0 == 17 || t0 == 33)) { num[nt] = n0; tipo[nt] = t0; nt++; }
        }
        e = dFim;
      }
      ok = 1;
    }
    p = q + (int64_t)tam;
  }
  if (!ok) goto ordem;
  for (i = 0; i < (int)ic->nb_streams; i++) {
    enum AVMediaType t = ic->streams[i]->codecpar->codec_type;
    if (t == AVMEDIA_TYPE_ATTACHMENT) continue;
    if (k >= nt || (t == AVMEDIA_TYPE_VIDEO && tipo[k] != 1) || (t == AVMEDIA_TYPE_AUDIO && tipo[k] != 2) ||
        (t == AVMEDIA_TYPE_SUBTITLE && tipo[k] != 17)) goto ordem;
    k++;
  }
  if (k != nt) goto ordem;
  for (i = 0, k = 0; i < (int)ic->nb_streams; i++)
    if (ic->streams[i]->codecpar->codec_type != AVMEDIA_TYPE_ATTACHMENT) ic->streams[i]->id = num[k++];
  return;
ordem:
  printf("[doador] android: Matroska track numbers not read (%d entries): track ids by order\n", nt);
  for (i = 0; i < (int)ic->nb_streams; i++) ic->streams[i]->id = i + 1;
}
// A blocking read (doa_sondar, doa_preabrir) on its own thread: the caller's
// thread keeps its own rede_lateral state.
static void lateral(void *(*f)(void *), void *a) {
  pthread_t t;
  if (pthread_create(&t, NULL, f, a) == 0) pthread_join(t, NULL);
  else { f(a); rede_lateral(0); }
}

enum { M_TOCA = 0, M_FORA };
// The player plays every track as it is (Media3 and its FFmpeg renderer
// convert when the TV/AVR needs it): nothing is copied or converted here.
static const char *const MODO_NOME[] = { "played by the player", "not offered" };
#define LISTADA(f) ((f)->modo != M_FORA)

typedef struct {
  int si, ord, canais, taxa, modo;
  int fonte, chave;                    // fo[] it comes from; the app's key (ord, or DOA_DOADOR(ord))
  int cid;                             // its container track id (AVStream->id = Media3's Format.id)
  enum AVCodecID id;
  char lingua[16], nome[96], codec[24];
} Faixa;

// An audio source: the playing file (fo[0]) or the donor (fo[1]).
typedef struct {
  char *url, *cab;
  char nome[96];                       // donor: the app's label for it ("" for the file itself)
  Leitor *lt;                          // its header's reader (Tizen's DtsEngine)
  AVFormatContext *ic;
  double v0, dur, fim;                 // its video's start, its length, the container's end (s)
  double desloc;                       // its time * k + desloc = the playing file's time (donor: starts + offset)
  double k;                            // its speed against the file (1; a PAL version 25/23.976)
  int64_t tam;                         // its size in bytes
  int sBusca;                          // the stream seeks go through (the one the index covers)
  int conectada;                       // its reader holds its cache (0 after fonteSoltar)
  int falhou; char motivo[160];
  long nSoltas;                        // connections given back
  // Its embedded TEXT subtitle tracks as the index (Cues) lists them: the
  // start of every indexed block, in its own time. Read from the seek index
  // prepFonte already loads: no byte more (the subtitle match, doadorleg.c).
  DoaLegInfo leg[DOA_LEG_MAX]; double *legT[DOA_LEG_MAX]; int nLeg;
} Fonte;

// One side of the automatic match: its audio decoded to band envelopes.
typedef struct {
  AVCodecContext *dec; SwrContext *swr; AVFrame *fr;
  DtsMatchEnv ev; double t0, ult; int cap, temT0, si;
  float *env[DTS_MATCH_BANDS];
} Lado;

typedef struct Sessao {
  atomic_int refs;
  atomic_int cancel;                   // stop/back: set by doa_fechar while every session thread polls it
  pthread_mutex_t m;                   // state below
  pthread_cond_t c;
  int pronto, falhou, audio;           // audio: index in fx[]
  atomic_int pedAudio, pedTotal;       // the player's reports: donor samples / renderer started, everything
  double abertoMs;                     // when doa_abrir opened it
  char motivo[160];
  Fonte fo[TBA_FONTES]; int nfo;
  char doadorLingua[64];               // the donor track to start on: these languages in order (comma-separated)
  int doadorFaixa;                     // the donor stream picked by hand (+1; 0 none)
  char dicaLingua[16], dicaCodec[24], dicaTitulo[96]; int dicaCanais;   // series memory's track
  int difOk, difCorte, difVel, difPpm; // doa_diferenca
  double fpsRazao;                     // the donor's frame rate / the file's (0 unknown)
  double legConf, legDesloc;           // the last subtitle match (confidence 0 none; fo[1].desloc it set)
  int legMs;                           // its offset (ms): a map installed while it is still in force is taken as it is
  int legOk;                           // the subtitles placed this donor: no follow (owner 18/11, the edit map does it)
  // THE EDIT MAP (doa_mapa_definir, owner 18/11): the file's stretches, each
  // with its own offset (ms against baseDe, as doadorMs). mpm guards it alone
  // (no other lock is taken inside): the mapping sent to the player reads it,
  // the app's thread writes it.
  pthread_mutex_t mpm;
  int mapaN;                           // 0 none: fo[1].desloc everywhere
  struct { double ini, fim; int ms, legMs, refinado; } mapa[DOA_MAPA_MAX];
  int mapaPos;                         // the stretch at the playhead (doa_posicao); -1 unknown
  double posApp;                       // the playhead, from the app (doa_posicao)
  int fino1Pend;                       // the first refine's result went to the app: its doa_desloc marks the stretch refined
  int mTrecho;                         // the running refine is this stretch's own (-1: the app's)
  int ppmPedido;                       // DoaAbrir.doador_ppm
  // automatic match (mm guards the sides while the player's packets feed them)
  pthread_mutex_t mm;
  int mEstado, mAuto, mNovo;           // 0 idle, 1 running, 2 found, 3 not found; mNovo: a result not taken yet
  int mFino;                           // the running match only refines (+-1 s around the offset, no wide search)
  int mArqTap;                         // the file's packets feed mArq (and mArq2): Tizen's converter tap
  int mArmD;                           // the donor's packets feed mDon
  Lado mArq, mDon;
  Lado mArq2;                          // a second file track scored with the first (doa_match_escolher DOA_MC_DUAS); si -1 none
  DoaMatchEscolha mEsc;                // the tracks the running match compares
  AVPacket *pkTap;                     // the packet being fed to the sides (the tap's thread, under mm)
  // THE TAP'S QUEUE (ANDROID): the player's packets are only copied here on
  // its loader threads; the tap's own thread (tapFio, nice 10, as Tizen's
  // matchFio) decodes them into the sides. Bounded: the oldest goes first.
  pthread_mutex_t tm;
  pthread_cond_t tc;
  struct { int fonte, si; int64_t pts; uint8_t *d; int n; } tfila[TAP_MAX];
  int tIni, tN, tVivo;
  long tBytes;
  long long tDescartes;                // packets dropped (the queue full)
  Leitor *mLt;                         // a wide search's own reader (cancelled on close)
  DoaDopasuj mRes;
  // following another cut
  int seguir, segAtivo, segFalhas, segPerdido, segEvento, segMs;
  int dFalhas, dSemResposta, dLento, dLentoDito;   // the donor's health: failures, slow reports
  double dLentoEm;                     // the first slow report of the running pair (ms)
  double segProx;                      // the file's time of the next look (s)
  int doadorPadrao;                    // start on the donor's track (else on `audio`)
  int doadorMs;                        // the donor's offset the app set (ms, positive = later)
  int doadorFeito;                     // its preparation ended (the watchdog stops); under m
  int doadorVencido;                   // the watchdog cancelled its reader
  double dur;                          // the file's container end
  int tbVideo;                         // DoaAbrir.tb_video: the picture is TorBox's burned stream
  Faixa fx[TBA_FAIXAS]; int nfx;
  // ANDROID: the hooks the next doa_* call on the app's thread runs (under m)
  int hAbrir, hMapa, hMapaSeek, hEscolher;
  int hAberto;                         // the player took the donor into its merged source
  int finoVale, finoMs;                // the last audio refine handed to the app: its doa_desloc does not seek
  // ANDROID: what the player reports (nativeDoadorEvento)
  int kKbs, kErros, kPcm, kRender, kPreparado;
  long long kSemByteMs;
  double kPrimeiraS;                   // the donor's first sample in the file's time (-1 none yet)
  char kErro[160];
  long long kPacotes[2];               // packets fed to the match by the player's tap
} Sessao;

static double deslocEm(Sessao *s, double t);
static pthread_mutex_t trava = PTHREAD_MUTEX_INITIALIZER;
static int (*casaLingua)(const char *, const char *);
void doa_definir_casa(int (*casa)(const char *, const char *)) { casaLingua = casa; }
// doa_match_definir (the app, main thread; read when a match starts).
static char mcOrig[16], mcLing[16], mcCodec[24];
static int mcCanais, mcLeve;
void doa_match_definir(const char *orig, const char *pedidaLingua, const char *pedidaCodec, int pedidaCanais, int leve) {
  pthread_mutex_lock(&trava);
  snprintf(mcOrig, sizeof mcOrig, "%s", orig ? orig : "");
  snprintf(mcLing, sizeof mcLing, "%s", pedidaLingua ? pedidaLingua : "");
  snprintf(mcCodec, sizeof mcCodec, "%s", pedidaCodec ? pedidaCodec : "");
  mcCanais = pedidaCanais; mcLeve = leve;
  pthread_mutex_unlock(&trava);
}
static Sessao *atual;
// The hooks (doa_android_hooks), set by video_android.c.
static pthread_mutex_t ganchosTrava = PTHREAD_MUTEX_INITIALIZER;
static DoaAndHooks ganchos;
void doa_android_hooks(const DoaAndHooks *h) {
  pthread_mutex_lock(&ganchosTrava);
  if (h) ganchos = *h; else memset(&ganchos, 0, sizeof ganchos);
  pthread_mutex_unlock(&ganchosTrava);
}

static Sessao *pegar(void) {
  Sessao *s;
  pthread_mutex_lock(&trava);
  s = atual;
  if (s) atomic_fetch_add(&s->refs, 1);
  pthread_mutex_unlock(&trava);
  return s;
}
// ---- automatic match: the sides (as the webOS engine's MatchSide) ----------------
static void ladoLiberar(Lado *l) {
  int b;
  avcodec_free_context(&l->dec); swr_free(&l->swr); av_frame_free(&l->fr);
  for (b = 0; b < DTS_MATCH_BANDS; b++) av_freep(&l->env[b]);
  memset(l, 0, sizeof *l);
}
// Ready to take `cap` blocks of stream `si` (decoder opened on its first packet).
static int ladoPreparar(Lado *l, int si, int cap) {
  int b;
  ladoLiberar(l);
  l->si = si; l->cap = cap;
  for (b = 0; b < DTS_MATCH_BANDS; b++) if (!(l->env[b] = av_malloc(sizeof(float) * (size_t)cap))) return -1;
  return 0;
}
static int ladoCheio(const Lado *l) { return l->ev.max > 0 && l->ev.n >= l->ev.max; }
static void ladoSig(const Lado *l, DtsMatchSig *g) {
  int b;
  for (b = 0; b < DTS_MATCH_BANDS; b++) g->env[b] = l->ev.max ? l->ev.env[b] : NULL;
  g->n = l->ev.n; g->t0 = l->temT0 ? l->t0 : 0;
}
static void ladoQuadro(Lado *l, AVFrame *fr, AVRational tb) {
  float buf[8192];
  uint8_t *out = (uint8_t *)buf;
  int got;
  if (!l->swr) {
    AVChannelLayout mono = AV_CHANNEL_LAYOUT_MONO;
    if (swr_alloc_set_opts2(&l->swr, &mono, AV_SAMPLE_FMT_FLT, fr->sample_rate, &fr->ch_layout, fr->format,
                            fr->sample_rate, 0, NULL) < 0 || swr_init(l->swr) < 0) { swr_free(&l->swr); av_frame_unref(fr); return; }
    dts_match_env_init(&l->ev, fr->sample_rate, l->env, l->cap);
  }
  if (!l->temT0) {
    int64_t p = fr->best_effort_timestamp != AV_NOPTS_VALUE ? fr->best_effort_timestamp : fr->pts;
    if (p == AV_NOPTS_VALUE) { av_frame_unref(fr); return; }
    l->t0 = p * av_q2d(tb); l->temT0 = 1;
  }
  got = swr_convert(l->swr, &out, 8192, (const uint8_t **)fr->extended_data, fr->nb_samples);
  if (got > 0) dts_match_env_push(&l->ev, buf, got);
  av_frame_unref(fr);
}
// One packet of the side's stream. A jump in its time (a seek while it
// fills) starts the capture over from there. 1 full.
static int ladoPacote(Lado *l, const AVPacket *p, const AVStream *st) {
  double t;
  if (!l->cap || ladoCheio(l)) return 1;
  if (p->stream_index != l->si) return 0;
  if (!l->dec) {
    const AVCodec *c = avcodec_find_decoder(st->codecpar->codec_id);
    if (!c || !(l->dec = avcodec_alloc_context3(c)) || !(l->fr = av_frame_alloc())) { avcodec_free_context(&l->dec); return 0; }
    avcodec_parameters_to_context(l->dec, st->codecpar);
    l->dec->pkt_timebase = st->time_base;
    if (st->codecpar->codec_id == AV_CODEC_ID_DTS) av_opt_set_int(l->dec->priv_data, "core_only", 1, 0);
    if (avcodec_open2(l->dec, c, NULL) < 0) { avcodec_free_context(&l->dec); av_frame_free(&l->fr); return 0; }
  }
  t = p->pts != AV_NOPTS_VALUE ? p->pts * av_q2d(st->time_base) : l->ult;
  if (l->temT0 && (t < l->ult - 0.5 || t > l->ult + 3.0)) {
    int b;
    avcodec_flush_buffers(l->dec);
    l->ev.n = 0; l->ev.accn = 0; for (b = 0; b < DTS_MATCH_BANDS; b++) l->ev.acc[b] = 0;
    l->temT0 = 0;
  }
  l->ult = t;
  if (avcodec_send_packet(l->dec, p) < 0) return 0;
  while (avcodec_receive_frame(l->dec, l->fr) == 0) ladoQuadro(l, l->fr, st->time_base);
  return ladoCheio(l);
}

static void soltar(Sessao *s) {
  if (!s || atomic_fetch_sub(&s->refs, 1) != 1) return;
  av_packet_free(&s->pkTap);
  while (s->tN) { av_free(s->tfila[s->tIni].d); s->tIni = (s->tIni + 1) % TAP_MAX; s->tN--; }
  pthread_mutex_destroy(&s->tm); pthread_cond_destroy(&s->tc);
  { int k; for (k = 0; k < TBA_FONTES; k++) {
      leitorFechar(s->fo[k].lt);
      free(s->fo[k].url); free(s->fo[k].cab);
      { int j; for (j = 0; j < s->fo[k].nLeg; j++) free(s->fo[k].legT[j]); }
    } }
  ladoLiberar(&s->mArq); ladoLiberar(&s->mDon); ladoLiberar(&s->mArq2);
  pthread_mutex_destroy(&s->m); pthread_cond_destroy(&s->c); pthread_mutex_destroy(&s->mm);
  pthread_mutex_destroy(&s->mpm);
  free(s);
}
static void falhar(Sessao *s, const char *porque) {
  pthread_mutex_lock(&s->m);
  if (!s->pronto && !s->falhou) {
    s->falhou = 1;
    snprintf(s->motivo, sizeof s->motivo, "%s", porque);
    printf("[doador] session failed: %s\n", porque);
    fflush(stdout);
  }
  pthread_cond_broadcast(&s->c);
  pthread_mutex_unlock(&s->m);
}

// ---- preparation ---------------------------------------------------------------
static int modoDe(const Faixa *f) { return f->id == AV_CODEC_ID_NONE ? M_FORA : M_TOCA; }

// Opens audio source k (0 the playing file, 1 the donor), lists its audio
// tracks into fx[] and reads its seek index now (not on the viewer's first
// seek). 0 = failed (the reason in fo[k].motivo; for the file itself the
// session fails, for the donor only its tracks are missing).
// SUBTITLE MATCH (owner 17/11): the embedded text subtitle tracks of a source
// as its seek index lists them. Matroska's Cues carry a point per subtitle
// block when the muxer indexed them (mkvmerge and FFmpeg do); FFmpeg puts them
// in the stream's index when it reads the Cues, which prepFonte just did. No
// byte is read for this. A track without points (Cues of the video only) is
// left out: the audio match then does the whole job.
static int ehTextoLeg(enum AVCodecID id) {
  return id == AV_CODEC_ID_SUBRIP || id == AV_CODEC_ID_TEXT || id == AV_CODEC_ID_ASS || id == AV_CODEC_ID_SSA ||
         id == AV_CODEC_ID_WEBVTT || id == AV_CODEC_ID_MOV_TEXT;
}
static int temSemCaixaL(const char *h, const char *n) {
  size_t k = strlen(n);
  for (; *h; h++) if (!strncasecmp(h, n, k)) return 1;
  return 0;
}
static int cmpDouble(const void *a, const void *b) {
  double x = *(const double *)a, y = *(const double *)b;
  return x < y ? -1 : x > y;
}
static void legendasIndice(Fonte *fo, const char *quem) {
  AVFormatContext *ic = fo->ic;
  int i, sem = 0, poucos = 0;
  fo->nLeg = 0;
  for (i = 0; ic && i < (int)ic->nb_streams && fo->nLeg < DOA_LEG_MAX; i++) {
    AVStream *st = ic->streams[i];
    int n = 0, j;
    double *t;
    DoaLegInfo *li;
    if (st->codecpar->codec_type != AVMEDIA_TYPE_SUBTITLE || !ehTextoLeg(st->codecpar->codec_id)) continue;
    n = avformat_index_get_entries_count(st);
    if (n <= 0) { sem++; continue; }
    if (n < 20) { poucos++; continue; }
    if (!(t = malloc(sizeof *t * (size_t)n))) continue;
    for (j = 0; j < n; j++) {
      const AVIndexEntry *e = avformat_index_get_entry(st, j);
      t[j] = e ? e->timestamp * av_q2d(st->time_base) : 0;
    }
    qsort(t, (size_t)n, sizeof *t, cmpDouble);
    li = &fo->leg[fo->nLeg];
    memset(li, 0, sizeof *li);
    { AVDictionaryEntry *l = av_dict_get(st->metadata, "language", NULL, 0), *ti = av_dict_get(st->metadata, "title", NULL, 0);
      snprintf(li->lingua, sizeof li->lingua, "%s", l && strcmp(l->value, "und") ? l->value : "");
      snprintf(li->nome, sizeof li->nome, "%s", ti ? ti->value : "");
      snprintf(li->codec, sizeof li->codec, "%s", avcodec_get_name(st->codecpar->codec_id));
      li->forcada = (st->disposition & AV_DISPOSITION_FORCED) || (ti && (temSemCaixaL(ti->value, "forced") || temSemCaixaL(ti->value, "sign"))); }
    li->n = n;
    li->falas = doa_falas(t, n, !strcmp(li->codec, "ass") || !strcmp(li->codec, "ssa"));
    fo->legT[fo->nLeg++] = t;
  }
  printf("[doador] %s: %d text subtitle track(s) indexed for the subtitle match", quem, fo->nLeg);
  for (i = 0; i < fo->nLeg; i++)
    printf("%s%s %s%s%s%.30s%s (%d points, %d lines)", i ? "; " : ": ", fo->leg[i].lingua[0] ? fo->leg[i].lingua : "und", fo->leg[i].codec,
           fo->leg[i].forcada ? " forced" : "", fo->leg[i].nome[0] ? " \"" : "", fo->leg[i].nome, fo->leg[i].nome[0] ? "\"" : "",
           fo->leg[i].n, fo->leg[i].falas);
  if (sem || poucos) printf(" | left out: %d without index points, %d with under 20", sem, poucos);
  printf("\n");
}
static int prepFonte(Sessao *s, int k) {
  Fonte *fo = &s->fo[k];
  double t0 = agoraMs();
  AVFormatContext *ic;
  int i, v = -1, nA = 0, n0 = s->nfx;
  const char *quem = k ? "donor" : "original file";
  char erro[128] = "";
  { Leitor *l = leitorNovo(fo->url, fo->cab);
    pthread_mutex_lock(&s->m);   // the donor's watchdog and doa_fechar read it
    fo->lt = l;
    if (l && ((k && s->doadorVencido) || s->cancel)) PARAR(l);
    pthread_mutex_unlock(&s->m); }
  if (!fo->lt) { snprintf(fo->motivo, sizeof fo->motivo, "out of memory"); fo->falhou = 1; return 0; }
  if (s->cancel) return 0;
  if (leitorDemux(fo->lt, erro, sizeof erro) < 0) {
    snprintf(fo->motivo, sizeof fo->motivo, "%s: %s", quem, erro); fo->falhou = 1; return 0;
  }
  fo->conectada = 1;
  fo->tam = fo->lt->total;
  ic = fo->ic = fo->lt->ic;
  if (ic->iformat && strstr(ic->iformat->name, "matroska")) mkvNumeros(fo->lt, ic);   // the player's track ids
  for (i = 0; i < (int)ic->nb_streams; i++) {
    AVStream *st = ic->streams[i];
    AVCodecParameters *p = st->codecpar;
    if (p->codec_type == AVMEDIA_TYPE_VIDEO && v < 0 && !(st->disposition & AV_DISPOSITION_ATTACHED_PIC)) v = i;
    if (p->codec_type == AVMEDIA_TYPE_AUDIO && s->nfx < TBA_FAIXAS) {
      Faixa *f = &s->fx[s->nfx++];
      AVDictionaryEntry *l = av_dict_get(st->metadata, "language", NULL, 0);
      AVDictionaryEntry *t = av_dict_get(st->metadata, "title", NULL, 0);
      f->si = i; f->ord = nA; f->id = p->codec_id; f->fonte = k;
      f->chave = k ? DOA_DOADOR(nA) : nA;
      f->cid = st->id;
      f->canais = p->ch_layout.nb_channels; f->taxa = p->sample_rate;
      snprintf(f->lingua, sizeof f->lingua, "%s", l && strcmp(l->value, "und") ? l->value : "");
      snprintf(f->nome, sizeof f->nome, "%s", t ? t->value : "");
      snprintf(f->codec, sizeof f->codec, "%s", avcodec_get_name(p->codec_id));
    }
    if (p->codec_type == AVMEDIA_TYPE_AUDIO) nA++;
  }
  for (i = 0; i < (int)ic->nb_streams; i++) ic->streams[i]->discard = AVDISCARD_ALL;
  fo->dur = ic->duration > 0 ? ic->duration / (double)AV_TIME_BASE : 0;
  fo->fim = (ic->start_time != AV_NOPTS_VALUE ? ic->start_time / (double)AV_TIME_BASE : 0) + fo->dur;   // as dts_remux's endS
  fo->v0 = 0;
  if (v >= 0 && ic->streams[v]->start_time != AV_NOPTS_VALUE)
    fo->v0 = ic->streams[v]->start_time * av_q2d(ic->streams[v]->time_base);
  else if (ic->start_time != AV_NOPTS_VALUE) fo->v0 = ic->start_time / (double)AV_TIME_BASE;
  // The seek index (Matroska reads its Cues on the first seek): read now, not
  // on the viewer's first seek. Seeks then go through the stream the index
  // covers (the video): with stream -1 FFmpeg picks the non-discarded audio,
  // which has no index entries, and falls back to reading the file forward
  // (log 14/11: seeks of 7-13 s; on the TV's FFmpeg 7.1 a seek back failed).
  // The video's index wins whenever it has one; else the audio with the most
  // entries. NEVER a subtitle track: its Cues can outnumber the video's, but
  // they start at its first line and skip the gaps, and a seek before them
  // left the reader at mid-file (log 14/11, TTGA Kaguya S03E02: segment 0 got
  // no audio and the player waited forever).
  // ANDROID: no segment is served from here; the index is still read for the
  // subtitle Cues (the subtitle match) and a wide search's seeks.
  // A header with no usable stream (a broken Tracks element: FFmpeg drops
  // what it cannot read) has no stream 0 to seek through: not this title.
  if (!ic->nb_streams) {
    snprintf(fo->motivo, sizeof fo->motivo, "%s: no audio or video track in its header", quem); fo->falhou = 1; return 0;
  }
  { double t1 = agoraMs();
    int r = -1, mais = -1;
    fo->sBusca = v >= 0 ? v : 0;
    if (fo->dur > 10)
      r = av_seek_frame(ic, fo->sBusca, av_rescale_q((int64_t)(fo->dur * 0.5 * AV_TIME_BASE), AV_TIME_BASE_Q,
                                                     ic->streams[fo->sBusca]->time_base), AVSEEK_FLAG_BACKWARD);
    if (v < 0 || avformat_index_get_entries_count(ic->streams[v]) <= 0)
      for (i = 0; i < (int)ic->nb_streams; i++) {
        int n = avformat_index_get_entries_count(ic->streams[i]);
        if (ic->streams[i]->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) continue;
        if (n > mais) { mais = n; if (n > 0) fo->sBusca = i; }
      }
    printf("[doador] %s: seek index %s in %.0f ms: seeks go through stream %d (%d entries)\n", quem, r >= 0 ? "read" : "NOT read",
           agoraMs() - t1, fo->sBusca, avformat_index_get_entries_count(ic->streams[fo->sBusca])); }
  legendasIndice(fo, quem);
  for (i = n0; i < s->nfx; i++) s->fx[i].modo = modoDe(&s->fx[i]);
  printf("[doador] %s open in %.0f ms (%s): %.1f s, video starts at %.3f s, %d audio track(s)%s; %ld range(s), %lld KB read\n", quem,
         agoraMs() - t0, ic->iformat ? ic->iformat->name : "?", fo->dur, fo->v0, s->nfx - n0,
         k && v < 0 ? "; NO VIDEO: its start is the container's" : "", fo->lt->pedidos, fo->lt->lidos / 1024);
  for (i = n0; i < s->nfx; i++)
    printf("[doador]   %s audio %d: %s %dch %d Hz, %s%s%s (track id %d) -> %s\n", k ? "donor" : "file", s->fx[i].ord, s->fx[i].codec,
           s->fx[i].canais, s->fx[i].taxa, s->fx[i].lingua[0] ? s->fx[i].lingua : "und", s->fx[i].nome[0] ? ", " : "",
           s->fx[i].nome, s->fx[i].cid, MODO_NOME[s->fx[i].modo]);
  fflush(stdout);
  return 1;
}

// The track the session starts on (the DEFAULT rendition): the donor's in the
// asked language (else its first offered track) when the donor leads, else
// the file's asked track, else its first offered one.
static int casa(const char *a, const char *b) {
  return a[0] && b[0] && (casaLingua ? casaLingua(a, b) : !strcasecmp(a, b));
}
static void escolherInicial(Sessao *s, int ordPedido) {
  int i;
  s->audio = -1;
  if (s->doadorPadrao && s->nfo > 1 && !s->fo[1].falhou) {
    // 1. The track picked by hand for this title.
    for (i = 0; i < s->nfx && s->audio < 0 && s->doadorFaixa > 0; i++)
      if (s->fx[i].fonte == 1 && s->fx[i].modo != M_FORA && s->fx[i].si == s->doadorFaixa - 1) s->audio = i;
    // 2. The series memory: in its language, the most like it.
    if (s->audio < 0 && s->dicaLingua[0]) {
      int melhor = -1;
      for (i = 0; i < s->nfx; i++) {
        const Faixa *f = &s->fx[i];
        int p;
        if (f->fonte != 1 || f->modo == M_FORA || !casa(f->lingua, s->dicaLingua)) continue;
        p = 1 + (s->dicaTitulo[0] && !strcasecmp(f->nome, s->dicaTitulo) ? 8 : 0) +
            (s->dicaCodec[0] && !strcmp(f->codec, s->dicaCodec) ? 4 : 0) + (s->dicaCanais && f->canais == s->dicaCanais ? 2 : 0);
        if (p > melhor) { melhor = p; s->audio = i; }
      }
    }
    // 3. The languages in order, then its first offered track.
    { const char *l = s->doadorLingua;
      while (s->audio < 0 && *l) {
        char um[16]; size_t k = strcspn(l, ",");
        snprintf(um, sizeof um, "%.*s", (int)(k < sizeof um ? k : sizeof um - 1), l);
        for (i = 0; i < s->nfx && s->audio < 0 && um[0]; i++)
          if (s->fx[i].fonte == 1 && s->fx[i].modo != M_FORA && casa(s->fx[i].lingua, um)) s->audio = i;
        l += k; if (*l == ',') l++;
      } }
    for (i = 0; i < s->nfx && s->audio < 0; i++) if (s->fx[i].fonte == 1 && s->fx[i].modo != M_FORA) s->audio = i;
  }
  for (i = 0; i < s->nfx && s->audio < 0; i++)
    if (s->fx[i].fonte == 0 && s->fx[i].chave == ordPedido && s->fx[i].modo != M_FORA) s->audio = i;
  for (i = 0; i < s->nfx && s->audio < 0; i++) if (s->fx[i].fonte == 0 && s->fx[i].modo != M_FORA) s->audio = i;
}

// One audio connection (owner 15/11, the TorBox budget): a reader not read
// gives its connection back; its demuxer and index stay, so taking it again
// is one Range request. ANDROID: Media3 plays both sources over its own
// connections (MediaHttpBudget.kt); these readers only read the headers, so
// both give theirs back once the session is ready.
static void fonteSoltar(Sessao *s, int k, const char *porque) {
  Fonte *fo = &s->fo[k];
  double t0 = agoraMs();
  if (!fo->lt || !fo->conectada) return;
  leitorSoltarCache(fo->lt);
  fo->conectada = 0; fo->nSoltas++;
  printf("[doador] %s gave its connection back in %.0f ms (%s)\n", k ? "donor" : "original file", agoraMs() - t0, porque);
  fflush(stdout);
}

// TorBox's burned picture (tbVideo): its playlist starts at the file's video
// start (as Passthrough maps it, tbaudio_tpk.c). ANDROID: Media3 puts the HLS
// playlist's first segment at 0, so the merged source's time is the file's
// time - v0: every time handed to the player is shifted by this.
static double tl0(const Sessao *s) { return s->tbVideo ? s->fo[0].v0 : 0.0; }

// Watches the donor's opening: past DOADOR_PRAZO_MS its reader is cancelled
// (prepFonte then fails) and the session goes on with the file's tracks.
static void *vigiaDoador(void *u) {
  Sessao *s = u;
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  ts.tv_sec += DOADOR_PRAZO_MS / 1000;
  pthread_mutex_lock(&s->m);
  while (!s->doadorFeito && !s->cancel)
    if (pthread_cond_timedwait(&s->c, &s->m, &ts) == ETIMEDOUT) break;
  if (!s->doadorFeito && !s->cancel && s->fo[1].lt) {
    s->doadorVencido = 1;
    PARAR(s->fo[1].lt);
  }
  pthread_mutex_unlock(&s->m);
  soltar(s);
  return NULL;
}

// The donor against the file (as the webOS engine, dts_engine.c): a debrid
// file not ready yet answers with a short clip that plays normally. Under two
// minutes for a picture of ten or more, or no audio and far shorter: the
// placeholder clip (the app retries it). Under half the file: not this title.
// 24/23.976, 25/24, 25/23.976 and back (webOS known_speed).
static int velocidadeConhecida(double k) {
  static const double conh[] = { 24000.0 / 23976.0, 25.0 / 24.0, 25000.0 / 23976.0 };
  int i;
  for (i = 0; i < 3; i++)
    if (fabs(k - conh[i]) < 0.15 * (conh[i] - 1.0) || fabs(k - 1.0 / conh[i]) < 0.15 * (conh[i] - 1.0)) return 1;
  return 0;
}
static double fpsDe(AVFormatContext *ic) {
  int i;
  for (i = 0; ic && i < (int)ic->nb_streams; i++) {
    AVStream *st = ic->streams[i];
    AVRational r;
    if (st->codecpar->codec_type != AVMEDIA_TYPE_VIDEO || (st->disposition & AV_DISPOSITION_ATTACHED_PIC)) continue;
    r = st->avg_frame_rate.num > 0 ? st->avg_frame_rate : st->r_frame_rate;
    return r.num > 0 && r.den > 0 ? av_q2d(r) : 0;
  }
  return 0;
}
// Shorter than this (s) in the menu's track list: the placeholder clip. The
// host test's fixtures are short, it lowers it.
#ifndef DOA_CLIP_S
#define DOA_CLIP_S 120
#endif
static int conferirDoador(Sessao *s) {
  Fonte *a = &s->fo[0], *b = &s->fo[1];
  int i, audio = 0;
  double fa = fpsDe(a->ic), fb = fpsDe(b->ic);
  for (i = 0; i < s->nfx; i++) audio += s->fx[i].fonte == 1;
  if ((!audio && b->dur > 0 && b->dur < a->dur / 2) || (b->dur > 0 && b->dur < 120 && a->dur > 600)) {
    snprintf(b->motivo, sizeof b->motivo, "%s", "External audio: this version is not ready on the debrid service yet (placeholder clip)");
    b->falhou = 1; return 0;
  }
  if (!audio) { snprintf(b->motivo, sizeof b->motivo, "%s", "External audio: the other version has no audio track"); b->falhou = 1; return 0; }
  if (b->dur > 0 && b->dur < a->dur / 2) {
    snprintf(b->motivo, sizeof b->motivo, "External audio: the other version lasts %.0f s, this one %.0f s (not cached?)", b->dur, a->dur);
    b->falhou = 1; return 0;
  }
  pthread_mutex_lock(&s->m);
  s->fpsRazao = fa > 0 && fb > 0 ? fb / fa : 0;
  // 24.000 against 23.976 is exactly 0.1 % (owner 17/11, Fight Club: a 4K
  // remux at 24.000 and a 1080p at 23.976, lengths 8342.2 / 8348.4 s, ~2.5 s
  // apart at 42 min). The old "> 0.001" left it out by a rounding hair.
  s->difVel = fa > 0 && fb > 0 && fabs(fa - fb) / fa >= 0.0009;
  // No speed asked and a known film/TV ratio the lengths confirm (a French
  // 25 fps version of a 23.976 picture): that speed from the start, so a
  // match has only the offset left to find (webOS, owner's log 14/11).
  s->difPpm = 0;
  // The lengths must also fit that speed better than none (a file whose
  // header rounds 23.976 to 24 keeps 1.0); the subtitle match confirms it.
  if (!s->ppmPedido && s->difVel && velocidadeConhecida(s->fpsRazao) && a->dur > 0 &&
      fabs(b->dur * s->fpsRazao / a->dur - 1.0) < 0.01 && fabs(b->dur * s->fpsRazao - a->dur) < fabs(b->dur - a->dur)) {
    s->fo[1].k = s->fpsRazao;
    s->difPpm = (int)lround((s->fpsRazao - 1.0) * 1e6);
    printf("[doador] donor at another speed (frame rates %.3f / %.3f, the lengths agree): played at ratio %.6f\n", fb, fa, s->fpsRazao);
  }
  // In the file's time: a sped-up version is not another cut.
  s->difCorte = (int)lround(b->dur * (s->difVel ? s->fpsRazao : 1.0) - a->dur);
  s->difOk = 1;
  pthread_mutex_unlock(&s->m);
  // Played at another speed: Tizen converted its tracks (a copy keeps its own
  // pace). ANDROID: the player's FFmpeg renderer resamples the donor by k
  // (DoaAndMapa.k, pitch follows) and encodes per the output choice.
  if (b->k != 1.0)
    for (i = 0; i < s->nfx; i++) {
      Faixa *f = &s->fx[i];
      if (f->fonte != 1 || f->modo == M_FORA) continue;
      printf("[doador]   donor audio %d at ratio %.6f -> resampled by the player (pitch follows)\n", f->ord, b->k);
    }
  printf("[doador] file fps %.3f %.1f s, donor fps %.3f %.1f s%s\n", fa, a->dur, fb, b->dur,
         s->difVel ? ": frame rates differ, its audio would drift" : "");
  return 1;
}

static void *preparar(void *u) {
  Sessao *s = u;
  double t0 = agoraMs();
  int ord = s->audio, i, nArq;
  rede_lateral(1);   // a side read: on a debrid host it waits for the C side's one connection
  if (!s->cancel && (prepFonte(s, 0) || (falhar(s, s->fo[0].motivo[0] ? s->fo[0].motivo : "original file did not open"), 0)) &&
      !s->cancel) {
    nArq = s->nfx;
    if (s->nfo > 1) {
      pthread_t tv;
      int ok;
      atomic_fetch_add(&s->refs, 1);
      if (pthread_create(&tv, NULL, vigiaDoador, s) == 0) pthread_detach(tv); else atomic_fetch_sub(&s->refs, 1);
      ok = prepFonte(s, 1);
      pthread_mutex_lock(&s->m);
      s->doadorFeito = 1;
      if (s->doadorVencido) { ok = 0; s->fo[1].falhou = 1; snprintf(s->fo[1].motivo, sizeof s->fo[1].motivo, "donor: no answer in %d s", DOADOR_PRAZO_MS / 1000); }
      pthread_cond_broadcast(&s->c);
      pthread_mutex_unlock(&s->m);
      if (ok) ok = conferirDoador(s);
      if (ok) {
        s->fo[1].desloc = s->fo[0].v0 - s->fo[1].v0 * s->fo[1].k + s->fo[1].desloc;   // desloc held the offset (ms / 1000) until here
        printf("[doador] donor \"%s\": %.1f s against the file's %.1f s (%+.1f s), starts %.3f vs %.3f s; its time %+.3f s = the file's\n",
               s->fo[1].nome, s->fo[1].dur, s->fo[0].dur, s->fo[1].dur - s->fo[0].dur, s->fo[1].v0, s->fo[0].v0, s->fo[1].desloc);
      } else {
        Leitor *l;
        printf("[doador] donor not offered: %s (the file's own tracks go on)\n", s->fo[1].motivo);
        s->fo[1].falhou = 1;
        // Its tracks leave the list (Tizen kept them in fx[]; here the list
        // is the player's merged source, which never gets this donor).
        pthread_mutex_lock(&s->m);
        l = s->fo[1].lt; s->fo[1].lt = NULL; s->fo[1].ic = NULL; s->fo[1].conectada = 0;
        { int j; for (j = 0; j < s->fo[1].nLeg; j++) { free(s->fo[1].legT[j]); s->fo[1].legT[j] = NULL; } s->fo[1].nLeg = 0; }
        s->nfx = nArq;
        pthread_mutex_unlock(&s->m);
        leitorFechar(l);
      }
      fflush(stdout);
    }
    escolherInicial(s, ord);
    if (s->audio < 0) { falhar(s, "no audio track Nuvio can serve"); soltar(s); return NULL; }
    s->dur = s->fo[0].fim;
    // Both sources read their header and index: Media3 plays them from here,
    // so both readers give their connection back now.
    for (i = 0; i < s->nfo; i++) fonteSoltar(s, i, "header and index read; the player plays it");
    pthread_mutex_lock(&s->m);
    if (!s->falhou && !s->cancel) {
      s->pronto = 1;
      // The player's side (the next doa_* call on the app's thread): the
      // donor into the merged source, its mapping, the starting track.
      s->hAbrir = s->nfo > 1 && !s->fo[1].falhou;
      s->hMapa = 1; s->hEscolher = 1;
      printf("[doador] ready in %.0f ms: %.1f s; audio %s %d%s\n", agoraMs() - t0, s->dur,
             s->fx[s->audio].fonte ? "donor" : "file", s->fx[s->audio].ord, s->nfo > 1 && !s->fo[1].falhou ? ", donor offered" : "");
    }
    pthread_cond_broadcast(&s->c);
    pthread_mutex_unlock(&s->m);
    fflush(stdout);
  } else if (!s->falhou) falhar(s, s->cancel ? "closed" : "preparation failed");
  soltar(s);
  return NULL;
}

// ---- automatic match and following another cut (as the webOS engine) -------------
#define MATCH_ESPERA_S   120     // the two captures fill while playing; paused longer: given up
#define MATCH_MAX_MS     3600000 // beyond the sync's reach: never applied
#define SEGUIR_A_CADA_S  120.0
typedef struct { Sessao *s; int automatico, seguir, fino, siD; } MatchPedido;   // siD >= 0: the donor read on its own (another track than the one playing)

// The file's audio the donor is compared with: the track in the donor
// track's language (a dub keeps the music and effects), else its first one
// with a decoder.
static int matchSiArquivo(Sessao *s, const Faixa *d) {
  int i, primeiro = -1;
  for (i = 0; i < s->nfx; i++) {
    const Faixa *f = &s->fx[i];
    if (f->fonte != 0 || !avcodec_find_decoder(f->id)) continue;
    if (primeiro < 0) primeiro = f->si;
    if (d && casa(f->lingua, d->lingua)) return f->si;
  }
  return primeiro;
}
// Tizen's taps (the converter's reads of the file: tapArquivo; the generator's
// reads of the donor: doadorOuvir) are the player's packets on Android:
// doa_android_pacote feeds the sides while these are on.
static void tapDesligar(Sessao *s) {
  pthread_mutex_lock(&s->mm); s->mArqTap = 0; pthread_mutex_unlock(&s->mm);
}
static void tapLimpar(Sessao *s) {
  pthread_mutex_lock(&s->tm);
  while (s->tN) { av_free(s->tfila[s->tIni].d); s->tIni = (s->tIni + 1) % TAP_MAX; s->tN--; }
  s->tIni = 0; s->tBytes = 0;
  pthread_mutex_unlock(&s->tm);
}
// The tap's thread: the queued packets decoded into the sides (ladoPacote),
// at low priority (Tizen's matchFio), never on the player's loader threads.
// It lives while the session does.
static void *tapFio(void *u) {
  Sessao *s = u;
#ifdef SYS_gettid
  setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 10);
#endif
  pthread_mutex_lock(&s->tm);
  for (;;) {
    int fonte, si, n;
    int64_t pts;
    uint8_t *d;
    while (!s->cancel && !s->tN) pthread_cond_wait(&s->tc, &s->tm);
    if (s->cancel) break;
    fonte = s->tfila[s->tIni].fonte; si = s->tfila[s->tIni].si; pts = s->tfila[s->tIni].pts;
    d = s->tfila[s->tIni].d; n = s->tfila[s->tIni].n;
    s->tIni = (s->tIni + 1) % TAP_MAX; s->tN--; s->tBytes -= n;
    pthread_mutex_unlock(&s->tm);
    pthread_mutex_lock(&s->mm);
    if (!s->pkTap) s->pkTap = av_packet_alloc();
    if (s->pkTap && (fonte ? s->mArmD : s->mArqTap) && s->fo[fonte].ic && si < (int)s->fo[fonte].ic->nb_streams &&
        av_packet_from_data(s->pkTap, d, n) == 0) {
      AVPacket *p = s->pkTap;
      AVStream *st = s->fo[fonte].ic->streams[si];
      d = NULL;   // the packet owns it now
      p->pts = p->dts = av_rescale_q(pts, (AVRational){1, 1000000}, st->time_base);
      p->stream_index = si;
      s->kPacotes[fonte]++;
      if (fonte == 0) { ladoPacote(&s->mArq, p, st); if (s->mArq2.cap) ladoPacote(&s->mArq2, p, st); }
      else ladoPacote(&s->mDon, p, st);
      av_packet_unref(p);
    }
    pthread_mutex_unlock(&s->mm);
    av_free(d);
    pthread_mutex_lock(&s->tm);
  }
  s->tVivo = 0;
  pthread_mutex_unlock(&s->tm);
  soltar(s);
  return NULL;
}
static void matchIniciar(Sessao *s, int automatico, int seguir);
static void matchIniciarF(Sessao *s, int automatico, int seguir, int fino);
static void matchIniciarT(Sessao *s, int automatico, int seguir, int fino, int trecho);
static double baseDe(const Sessao *s, double k) { return s->fo[0].v0 - s->fo[1].v0 * k; }
static int msDe(const Sessao *s, double off, double k) { return (int)lround((off - baseDe(s, k)) * 1000.0); }
// THE EDIT MAP: the stretch at the file's time t (under mpm).
static int trechoEm(const Sessao *s, double t) {
  int i;
  for (i = 0; i + 1 < s->mapaN && t >= s->mapa[i].fim; i++) {}
  return i;
}
// THE DONOR'S OFFSET AT THE FILE'S TIME t (owner 18/11): its time * k + this
// = the file's. The edit map's stretch there, else the one offset. Everything
// that places the donor asks here (the mapping, the match's centre, the
// follow, the opening check).
static double deslocEm(Sessao *s, double t) {
  double d;
  pthread_mutex_lock(&s->mpm);
  d = s->mapaN > 0 ? baseDe(s, s->fo[1].k) + s->mapa[trechoEm(s, t)].ms / 1000.0 : s->fo[1].desloc;
  pthread_mutex_unlock(&s->mpm);
  return d;
}
// The player's side: a new mapping on the next doa_* call (seek: 1 the player
// seeks in place, 0 the next samples carry it).
static void pedirMapa(Sessao *s, int seek) {
  pthread_mutex_lock(&s->m);
  s->hMapa = 1; s->hMapaSeek |= seek ? 1 : 0;
  pthread_mutex_unlock(&s->m);
}
static void deslocAplicar(Sessao *s, int ms) {
  pthread_mutex_lock(&s->mpm);
  s->fo[1].desloc = baseDe(s, s->fo[1].k) + ms / 1000.0;
  s->doadorMs = ms;
  pthread_mutex_unlock(&s->mpm);
  // Tizen repositioned its generator for the next segment (no player seek):
  // here the next samples carry it.
  pedirMapa(s, 0);
}
// The best places over several searches, 0.5 s apart, best first.
static void candAdd(int *n, double *off, double *sc, double o, double v) {
  int i, k;
  for (i = 0; i < *n; i++) if (fabs(off[i] - o) < 0.5) { if (v > sc[i]) { sc[i] = v; off[i] = o; } goto ordem; }
  if (*n < DTS_MATCH_CAND) { off[*n] = o; sc[*n] = v; (*n)++; }
  else if (v > sc[*n - 1]) { off[*n - 1] = o; sc[*n - 1] = v; }
ordem:
  for (i = 1; i < *n; i++) for (k = i; k > 0 && sc[k] > sc[k - 1]; k--) {
    double t = sc[k]; sc[k] = sc[k - 1]; sc[k - 1] = t; t = off[k]; off[k] = off[k - 1]; off[k - 1] = t;
  }
}
static int tentarConfirmar(const DtsMatchSig *sm, const DtsMatchSig *sd, double k, DtsMatchResult *r) {
  int i;
  for (i = 0; i < r->ncand; i++)
    if (r->cand_score[i] >= 0.10 && dts_match_verify(sm, sd, k, r->cand_off[i])) {
      printf("[doador] match: %.3f s (score %.2f) confirmed on both halves of the capture\n", r->cand_off[i], r->cand_score[i]);
      r->offset_s = r->cand_off[i]; r->score = r->cand_score[i]; r->confident = 1;
      return 1;
    }
  return 0;
}
static void respiro(void) { usleep(1000); }
// A wide search's capture: the donor read on its own from `de` for `seg` s
// (its own reader over Range requests; the matchFio thread is a side read).
static int capturar(Sessao *s, int si, double de, double seg, Lado *out) {
  Leitor *e = leitorNovo(s->fo[1].url, s->fo[1].cab);
  AVFormatContext *ic;
  AVPacket *pk;
  char erro[128] = "";
  int i, v = -1, r = -1;
  if (!e) return -1;
  pthread_mutex_lock(&s->m);
  if (s->cancel) { pthread_mutex_unlock(&s->m); leitorFechar(e); return -1; }
  s->mLt = e;
  pthread_mutex_unlock(&s->m);
  if (leitorDemux(e, erro, sizeof erro) == 0 && (ic = e->ic) && si < (int)ic->nb_streams &&
      ladoPreparar(out, si, (int)(seg * DTS_MATCH_HZ) + DTS_MATCH_HZ) == 0) {
    for (i = 0; i < (int)ic->nb_streams; i++) {
      if (v < 0 && ic->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) v = i;
      if (i != si) ic->streams[i]->discard = AVDISCARD_ALL;
    }
    if (v < 0) v = si;
    av_seek_frame(ic, v, av_rescale_q((int64_t)(de * AV_TIME_BASE), AV_TIME_BASE_Q, ic->streams[v]->time_base), AVSEEK_FLAG_BACKWARD);
    if ((pk = av_packet_alloc())) {
      double fim = de + seg + 60.0;
      while (!s->cancel && av_read_frame(ic, pk) >= 0) {
        int cheio = 0;
        if (pk->stream_index == si) {
          cheio = ladoPacote(out, pk, ic->streams[si]);
          if (pk->pts != AV_NOPTS_VALUE && pk->pts * av_q2d(ic->streams[si]->time_base) > fim) cheio = 1;
        }
        av_packet_unref(pk);
        if (cheio) break;
      }
      av_packet_free(&pk);
    }
    if (out->ev.n >= 5 * DTS_MATCH_HZ && out->temT0) r = 0;
  } else if (!s->cancel) printf("[doador] match: the donor's own reader did not open: %s\n", erro);
  printf("[doador] android: the donor's own read: %ld range(s), %lld KB\n", e->pedidos, e->lidos / 1024);
  pthread_mutex_lock(&s->m); s->mLt = NULL; pthread_mutex_unlock(&s->m);
  leitorFechar(e);
  return r;
}
static void matchFim(Sessao *s, int achou, const DoaDopasuj *r) {
  pthread_mutex_lock(&s->m);
  s->mRes = *r; s->mEstado = achou ? 2 : 3; s->mNovo = 1;
  pthread_mutex_unlock(&s->m);
}

static void *matchFio(void *u) {
  MatchPedido *pd = u;
  Sessao *s = pd->s;
  int seguir = pd->seguir, fino = pd->fino, siD = pd->siD, i, q, nk, achou = 0, como = 0, ncand = 0, trecho = s->mTrecho;
  double legD, tIni = -1e18, tFim = 1e18;
  Lado proprio;
  double t0 = agoraMs(), k0, kf, ks[2], center, off = 0, razao = 1, score = 0, cand[DTS_MATCH_CAND], candSc[DTS_MATCH_CAND];
  DtsMatchSig sm, sd, sm2;
  int dual = 0;
  DoaDopasuj res;
  free(pd);
  memset(&proprio, 0, sizeof proprio);
  rede_lateral(1);   // a wide search's own read is a side read (one connection on a debrid host)
#ifdef SYS_gettid
  setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 10);
#endif
  dts_match_respiro = respiro;
  memset(&res, 0, sizeof res);
  // The captures fill while playing (~40 s): the file's track(s) from the
  // converter's reads, the donor's from the generator's (ANDROID: both from
  // the player's packets, doa_android_pacote). Another of the
  // donor's tracks than the playing one may not come (a donor read ahead):
  // 10 s after the file's are full, its own read below takes over.
  { double arqCheio = 0;
    for (;;) {
      int prontos, arq, tocaDoador;
      pthread_mutex_lock(&s->mm);
      arq = ladoCheio(&s->mArq) && (!s->mArq2.cap || ladoCheio(&s->mArq2));
      prontos = arq && ladoCheio(&s->mDon);
      pthread_mutex_unlock(&s->mm);
      if (arq && !arqCheio) arqCheio = agoraMs();
      if (arq && siD >= 0 && agoraMs() - arqCheio > 10000.0) prontos = 1;
      tocaDoador = s->audio >= 0 && s->fx[s->audio].fonte == 1;
      if (prontos || s->cancel || !tocaDoador || agoraMs() - t0 > MATCH_ESPERA_S * 1000.0) break;
      usleep(200000);
    } }
  tapDesligar(s);
  pthread_mutex_lock(&s->mm); s->mArmD = 0; pthread_mutex_unlock(&s->mm);
  ladoSig(&s->mArq, &sm); ladoSig(&s->mDon, &sd);
  dual = s->mArq2.cap > 0;
  if (dual) ladoSig(&s->mArq2, &sm2);
  // SAME LANGUAGE ON BOTH SIDES (owner 17/11): the tracks of one file are in
  // sync with each other, so when the donor track playing has no language in
  // the file (an Italian dub), the donor's track in a language the file has is
  // read on its own over the same stretch, and its offset is the playing one's.
  if (siD >= 0 && !s->cancel && sm.n >= (DTS_MATCH_WIN_S + 10) * DTS_MATCH_HZ && sd.n < (DTS_MATCH_WIN_S + 10) * DTS_MATCH_HZ) {
    printf("[doador] match: the donor's reads gave %.1f s of its track %d: reading it on its own\n", sd.n / (double)DTS_MATCH_HZ, siD);
    const double tm = sm.t0 + sm.n / 2.0 / DTS_MATCH_HZ, pad = DTS_MATCH_WIN_S / 2.0 + 5.0;
    const double kk = s->fo[1].k > 0 ? s->fo[1].k : 1.0, raio = fino ? 1.0 : 10.0, c = deslocEm(s, tm);
    double lo = (tm - pad - (c + raio)) / kk - 2.0, hi = (tm + pad - (c - raio)) / kk + 2.0, mb;
    int64_t total = s->fo[1].tam;
    if (lo < 0) lo = 0;
    mb = total > 0 && s->fo[1].dur > 0 ? total / s->fo[1].dur * (hi - lo) / 1048576.0 : 0;
    if (mb > 300) printf("[doador] match: the donor's same-language track would need about %.0f MB read, skipped\n", mb);
    else {
      printf("[doador] match: reading the donor's track %d (same language as the file's %d) on its own, %.0f-%.0f s (about %.0f MB)\n",
             siD, s->mArq.si, lo, hi, mb);
      fflush(stdout);
      if (capturar(s, siD, lo, hi - lo, &proprio) == 0) ladoSig(&proprio, &sd);
      else printf("[doador] match: the donor's own read did not fill\n");
    }
  }
  printf("[doador] match%s: captured %.1f s of the file at %.1f s and %.1f s of the donor at %.1f s in %.0f ms\n",
         seguir ? " (follow)" : fino ? " (audio refine)" : "",
         sm.n / (double)DTS_MATCH_HZ, sm.t0, sd.n / (double)DTS_MATCH_HZ, sd.t0, agoraMs() - t0);
  k0 = s->fo[1].k; kf = s->fpsRazao;
  ks[0] = k0; ks[1] = kf; nk = kf > 0 && fabs(kf - k0) > 0.0005 && !seguir && !fino ? 2 : 1;
  // Near the offset in force where the capture was (the edit map's stretch there).
  center = deslocEm(s, sm.t0 + sm.n / 2.0 / DTS_MATCH_HZ);
  // A stretch's own refine: the subtitles' share is that stretch's (its offset
  // from the map, before any shift), and the capture must lie inside it.
  legD = s->legDesloc;
  pthread_mutex_lock(&s->mpm);
  if (trecho >= 0 && trecho < s->mapaN) {
    legD = baseDe(s, k0) + s->mapa[trecho].legMs / 1000.0;
    tIni = s->mapa[trecho].ini; tFim = s->mapa[trecho].fim;
  }
  pthread_mutex_unlock(&s->mpm);
  if (!s->cancel && sm.n >= (DTS_MATCH_WIN_S + 10) * DTS_MATCH_HZ && sd.n >= (DTS_MATCH_WIN_S + 10) * DTS_MATCH_HZ) {
    // 1. Near the current offset, from what was played.
    for (q = 0; q < nk; q++) {
      DtsMatchResult r, r2;
      // The refine (the subtitle match placed it already): +-1 s only.
      int got = dts_match_search(&sm, &sd, ks[q], center, fino ? 1.0 : 10.0, &r), got2 = 0;
      if (got && !r.confident) tentarConfirmar(&sm, &sd, ks[q], &r);
      printf("[doador] match: ratio %.5f%s: %s offset %d ms (was %d) score %.2f margin %.2f\n", ks[q], dual ? " (the file's first track)" : "",
             got && r.confident ? "found" : "not trusted", got ? msDe(s, r.offset_s, ks[q]) : 0, s->doadorMs, got ? r.score : 0.0, got ? r.margin : 0.0);
      if (dual && sm2.n >= (DTS_MATCH_WIN_S + 10) * DTS_MATCH_HZ) {
        // TWO FILE TRACKS (owner 18/11): the donor against the file's track in
        // its own language and the file's original-language track; each
        // candidate scored by both (their mean), so a dub track of the file
        // that is off is outvoted by the original.
        double o[2 * DTS_MATCH_CAND], md[2 * DTS_MATCH_CAND], a1[2 * DTS_MATCH_CAND], a2[2 * DTS_MATCH_CAND];
        int nm, b;
        got2 = dts_match_search(&sm2, &sd, ks[q], center, fino ? 1.0 : 10.0, &r2);
        if (got2 && !r2.confident) tentarConfirmar(&sm2, &sd, ks[q], &r2);
        printf("[doador] match: ratio %.5f (the file's original-language track): %s offset %d ms score %.2f margin %.2f\n", ks[q],
               got2 && r2.confident ? "found" : "not trusted", got2 ? msDe(s, r2.offset_s, ks[q]) : 0, got2 ? r2.score : 0.0, got2 ? r2.margin : 0.0);
        nm = doa_match_somar(got ? r.cand_off : NULL, got ? r.cand_score : NULL, got ? r.ncand : 0,
                             got2 ? r2.cand_off : NULL, got2 ? r2.cand_score : NULL, got2 ? r2.ncand : 0, 0.10, o, md, a1, a2, 2 * DTS_MATCH_CAND);
        for (b = 0; b < nm; b++)
          printf("[doador] match (two tracks): %+d ms: audio (file track %d) %.2f + audio (file track %d) %.2f, mean %.2f\n",
                 msDe(s, o[b], ks[q]), s->mArq.si, a1[b], s->mArq2.si, a2[b], md[b]);
        if (q == 0) for (b = 0; b < nm; b++) candAdd(&ncand, cand, candSc, o[b], md[b]);
        if (nm > 0 && a1[0] >= 0.10 && a2[0] >= 0.10 && a1[0] + a2[0] >= 0.40 && (nm < 2 || md[0] - md[1] >= 0.05)) {
          if (!achou || md[0] > score) {
            achou = 1; como = fino ? 7 : 1; off = o[0]; razao = ks[q]; score = md[0];
            printf("[doador] match (two tracks): %+d ms wins (mean %.2f%s)\n", msDe(s, o[0], ks[q]), md[0], nm > 1 ? "" : ", alone");
          }
        } else if (got2 && r2.confident && (!achou || r2.score > score)) {
          // No clear sum: the original-language track's own pick (the most correct one).
          achou = 1; como = fino ? 7 : 1; off = r2.offset_s; razao = ks[q]; score = r2.score;
          printf("[doador] match (two tracks): no clear sum, the original-language track's %+d ms\n", msDe(s, r2.offset_s, ks[q]));
        } else if (got && r.confident && (!achou || r.score > score)) {
          achou = 1; como = fino ? 7 : 1; off = r.offset_s; razao = ks[q]; score = r.score;
        }
        continue;
      }
      if (got && q == 0) for (i = 0; i < r.ncand; i++) candAdd(&ncand, cand, candSc, r.cand_off[i], r.cand_score[i]);
      if (got && r.confident && (!achou || r.score > score)) { achou = 1; como = fino ? 7 : 1; off = r.offset_s; razao = ks[q]; score = r.score; }
    }
    // 1b. SUBTITLES + AUDIO (owner 18/11, "add up the score"): the refine's
    // candidates get the subtitle match's share on top of their audio score.
    // Subtitles written by different people start lines a few hundred ms
    // apart (log 9: subtitles +2347, audio +1980, the owner confirmed 1980),
    // so within 0.5 s of their offset they back every candidate the same and
    // the audio decides; farther, their share fades. A candidate the audio
    // alone did not trust is taken when the sum is clear.
    if (fino && s->legConf > 0 && ncand > 0) {
      int mi = -1;
      double mv = -1, seg = -1;
      for (i = 0; i < ncand; i++) {
        double dd = fabs(cand[i] - legD), sub = s->legConf * 0.5 * (dd <= 0.5 ? 1.0 : exp(-pow((dd - 0.5) / 0.3, 2)));
        double v = candSc[i] + sub;
        printf("[doador] match (subtitles + audio): %+d ms: audio %.2f + subtitles %.2f = %.2f\n", msDe(s, cand[i], k0), candSc[i], sub, v);
        if (v > mv) { seg = mv; mv = v; mi = i; } else if (v > seg) seg = v;
      }
      if (mi >= 0 && candSc[mi] >= 0.30 && (seg < 0 || mv - seg >= 0.10)) {
        if (!achou || fabs(off - cand[mi]) > 0.05)
          printf("[doador] match (subtitles + audio): %+d ms wins (%.2f, next %.2f)\n", msDe(s, cand[mi], k0), mv, seg < 0 ? 0.0 : seg);
        achou = 1; como = 7; off = cand[mi]; razao = k0; score = candSc[mi];
      } else if (mi >= 0 && achou && fabs(off - cand[mi]) > 0.05) {
        // The sum is not clear and the audio's own pick is not its winner: no move.
        printf("[doador] match (subtitles + audio): no clear winner (%.2f vs %.2f): the subtitles' offset stays\n", mv, seg);
        achou = 0;
      }
    }
    // 2. Not near (a click, not the follow, not the refine): the donor read
    // on its own where the lengths suggest, +-60 s, +-5 min (webOS match_job_run).
    if (!achou && !seguir && !fino && !s->cancel) {
      const double tm = sm.t0 + sm.n / 2.0 / DTS_MATCH_HZ, base = baseDe(s, k0), pad = DTS_MATCH_WIN_S / 2.0 + 5.0;
      int64_t total = s->fo[1].tam;
      const double bps = total > 0 && s->fo[1].dur > 0 ? total / s->fo[1].dur : 0;
      int corte = s->difCorte, longe = abs(corte) > 600, n = 0;
      struct { double c, r, capMb; int como; } st[5];
      if (abs(corte) > 10) {
        double h1 = -corte + base, h2 = -corte * (s->fo[0].dur > 0 ? tm / s->fo[0].dur : 0) + base;
        if (!longe) { st[n].c = h1; st[n].r = 10; st[n].capMb = 1e9; st[n++].como = 2; }
        if (longe || (fabs(h2 - h1) > 15 && fabs(h2 - center) > 15)) { st[n].c = h2; st[n].r = longe ? 60 : 10; st[n].capMb = 300; st[n++].como = 2; }
        if (longe) {
          double c = h2, r = 150;
          if (corte < 0 && c - r < base) c = base + r;
          if (corte > 0 && c + r > base) c = base - r;
          st[n].c = c; st[n].r = r; st[n].capMb = 300; st[n++].como = 4;
        }
      }
      st[n].c = center; st[n].r = 60; st[n].capMb = 300; st[n++].como = 3;
      if (!longe) { st[n].c = center; st[n].r = 300; st[n].capMb = 300; st[n++].como = 4; }
      for (i = 0; i < n && !s->cancel && !achou; i++) {
        double lo = 1e18, hi = -1e18, mb;
        Lado lado;
        if (st[i].como == 2 && fabs(st[i].c - center) < 10) continue;   // the near search covered it
        for (q = 0; q < nk; q++) {
          double a = (tm - pad - (st[i].c + st[i].r)) / ks[q], b = (tm + pad - (st[i].c - st[i].r)) / ks[q];
          if (a < lo) lo = a;
          if (b > hi) hi = b;
        }
        lo -= 2.0; hi += 2.0;
        if (lo < 0) lo = 0;
        if (hi <= lo + 5.0) continue;
        mb = bps * (hi - lo) / 1048576.0;
        if (bps > 0 && mb > st[i].capMb) {
          printf("[doador] match: +-%.0f s skipped, about %.0f MB of the donor to read\n", st[i].r, mb);
          res.pesado = 1; continue;
        }
        printf("[doador] match: %s, reading %.0f s of the donor (about %.0f MB)\n",
               st[i].como == 2 ? "trying the offset its length suggests" : st[i].r < 100 ? "searching +-60 s" : "searching +-5 min", hi - lo, mb);
        fflush(stdout);
        memset(&lado, 0, sizeof lado);
        if (capturar(s, siD >= 0 ? siD : s->mDon.si, lo, hi - lo, &lado) == 0) {
          DtsMatchSig sw;
          ladoSig(&lado, &sw);
          for (q = 0; q < nk; q++) {
            DtsMatchResult r;
            int got = dts_match_search(&sm, &sw, ks[q], st[i].c, st[i].r, &r);
            if (got && !r.confident) tentarConfirmar(&sm, &sw, ks[q], &r);
            if (got && r.confident && (!achou || r.score > score)) { achou = 1; como = st[i].como; off = r.offset_s; razao = ks[q]; score = r.score; }
            if (got && q == 0) for (int c = 0; c < r.ncand; c++) candAdd(&ncand, cand, candSc, r.cand_off[c], r.cand_score[c]);
            printf("[doador] match: ratio %.5f around %.1f s: offset %.3f s score %.2f margin %.2f%s\n", ks[q], st[i].c - base,
                   r.offset_s - base, r.score, r.margin, r.confident ? " (trusted)" : "");
          }
        }
        ladoLiberar(&lado);
      }
    }
  }
  for (i = 0; i < ncand && res.ncand < 3; i++) {
    int m = msDe(s, cand[i], k0);
    if (m > MATCH_MAX_MS || m < -MATCH_MAX_MS) continue;
    res.cand_ms[res.ncand] = m; res.cand_pct[res.ncand++] = (int)lround(candSc[i] * 100.0);
  }
  if (achou) {
    res.ms = msDe(s, off, razao); res.como = como;
    res.ppm = razao != 1.0 ? (int)lround((razao - 1.0) * 1e6) : 0;
    if (res.ms > MATCH_MAX_MS || res.ms < -MATCH_MAX_MS) {
      printf("[doador] match: %d ms is beyond the sync's reach, not applied\n", res.ms);
      achou = 0;
    }
  }
  if (!achou) res.dica_ms = abs(s->difCorte) > 10 && abs(s->difCorte) <= 600 ? -s->difCorte * 1000 : 0;
  if (fino) res.como = 7;
  // Owner's logs 5-7: every "not found" there was a capture cut short (another
  // pick, or the player left) before the search ran. Said as it is.
  if (!achou && s->cancel)
    printf("[doador] match%s: cancelled after %.0f ms (the session closed before the search; %.1f s of the file and %.1f s of the donor captured)\n",
           seguir ? " (follow)" : fino ? " (audio refine)" : "", agoraMs() - t0, sm.n / (double)DTS_MATCH_HZ, sd.n / (double)DTS_MATCH_HZ);
  else if (!achou && (sm.n < (DTS_MATCH_WIN_S + 10) * DTS_MATCH_HZ || sd.n < (DTS_MATCH_WIN_S + 10) * DTS_MATCH_HZ))
    printf("[doador] match%s: not searched in %.0f ms (under %d s captured: paused, seeking or not playing the donor)\n",
           seguir ? " (follow)" : fino ? " (audio refine)" : "", agoraMs() - t0, DTS_MATCH_WIN_S + 10);
  else
  printf("[doador] match%s: %s in %.0f ms%s\n", seguir ? " (follow)" : fino ? " (audio refine)" : "", achou ? "found" : "not found", agoraMs() - t0,
         achou ? "" : res.pesado ? " (a wide search skipped for its download)" : "");
  if (fino && trecho >= 0) {
    // A STRETCH'S OWN REFINE (owner 18/11): only that stretch's offset in the
    // server changes, for the segments not made yet (ANDROID: the player's
    // mapping, for the samples not read yet); no seek, no reopen, not
    // a match result for the app (event 5 updates the offset it shows when
    // the playhead is there). A capture outside the stretch (a seek, or it ran
    // over the edit) says nothing about it: dropped.
    double c0 = sm.t0, c1 = sm.t0 + sm.n / (double)DTS_MATCH_HZ;
    int antes = 0, depois = 0, dentro = c0 >= tIni - 0.5 && c1 <= tFim + 0.5;
    pthread_mutex_lock(&s->mpm);
    if (trecho < s->mapaN) {
      antes = s->mapa[trecho].ms;
      if (achou && dentro && fabs(razao - k0) < 1e-6) {
        depois = msDe(s, off, razao);
        s->mapa[trecho].ms = depois; s->mapa[trecho].refinado = 1;
        if (s->mapaPos == trecho && depois != s->doadorMs) { s->doadorMs = depois; s->segEvento = 5; s->segMs = depois; }
      } else s->mapa[trecho].refinado = -1;
    }
    pthread_mutex_unlock(&s->mpm);
    if (achou && dentro && fabs(razao - k0) < 1e-6 && depois != antes) pedirMapa(s, 0);
    if (achou && dentro && fabs(razao - k0) < 1e-6)
      printf("[doador] stretch %d refined: %+d -> %+d ms (audio score %.2f, captured %.0f-%.0f s)\n", trecho + 1, antes, depois, score, c0, c1);
    else if (!dentro)
      printf("[doador] stretch %d (%.0f-%.0f s): the refine's capture (%.0f-%.0f s) is not inside it: dropped, %+d ms kept\n", trecho + 1,
             tIni, tFim, c0, c1, antes);
    else printf("[doador] stretch %d: refine not found, %+d ms kept\n", trecho + 1, antes);
    pthread_mutex_lock(&s->m); s->mEstado = 0; s->mTrecho = -1; pthread_mutex_unlock(&s->m);
  } else if (seguir) {
    // The follow corrects the offset by itself; the app hears of it.
    pthread_mutex_lock(&s->m);
    if (achou && fabs(razao - k0) < 1e-6) {
      s->segFalhas = 0; s->segPerdido = 0;
      if (abs(res.ms - s->doadorMs) > 250) {
        pthread_mutex_unlock(&s->m);
        deslocAplicar(s, res.ms);
        pthread_mutex_lock(&s->m);
        s->segEvento = 4; s->segMs = res.ms;
        printf("[doador] follow: a shift of %+d ms (a gap longer in one version): offset %+d ms now\n", res.ms - s->doadorMs, res.ms);
      }
    } else if (++s->segFalhas >= 2 && !s->segPerdido) {
      s->segPerdido = 1; s->segEvento = 3; s->segMs = s->doadorMs;
      printf("[doador] follow: lost it (two looks without a trusted place): use Match automatically\n");
    }
    s->segProx = sm.t0 + sm.n / (double)DTS_MATCH_HZ + SEGUIR_A_CADA_S;
    s->mEstado = 0;
    pthread_mutex_unlock(&s->m);
  } else {
    // The first refine with an edit map: its doa_desloc shifts every stretch
    // and marks the playhead's refined.
    if (fino && achou) {
      pthread_mutex_lock(&s->mpm);
      s->fino1Pend = 1;
      if (s->mapaN > 0) s->mapa[trechoEm(s, sm.t0 + sm.n / 2.0 / DTS_MATCH_HZ)].refinado = 1;
      pthread_mutex_unlock(&s->mpm);
    }
    matchFim(s, achou, &res);
    // Another cut and "Follow through the whole film": from this find on, only
    // for a donor the subtitles could not place (owner 18/11).
    if (achou && s->seguir && abs(s->difCorte) > 10 && !s->legOk && !fino) {
      pthread_mutex_lock(&s->m);
      s->segAtivo = 1; s->segFalhas = 0; s->segPerdido = 0;
      s->segProx = sm.t0 + sm.n / (double)DTS_MATCH_HZ + SEGUIR_A_CADA_S;
      pthread_mutex_unlock(&s->m);
      printf("[doador] follow: on (the lengths differ by %d s), next look in %.0f s\n", s->difCorte, SEGUIR_A_CADA_S);
    }
  }
  fflush(stdout);
  ladoLiberar(&proprio);
  soltar(s);
  return NULL;
}
static void matchIniciar(Sessao *s, int automatico, int seguir) { matchIniciarT(s, automatico, seguir, 0, -1); }
static void matchIniciarF(Sessao *s, int automatico, int seguir, int fino) { matchIniciarT(s, automatico, seguir, fino, -1); }
// A failed start: the app hears "not found" (not for the follow, nor for a
// stretch's own refine, which only marks the stretch tried).
static void matchNaoComecou(Sessao *s, int seguir, int trecho) {
  if (trecho >= 0) {
    pthread_mutex_lock(&s->mpm);
    if (trecho < s->mapaN && !s->mapa[trecho].refinado) s->mapa[trecho].refinado = -1;
    pthread_mutex_unlock(&s->mpm);
  } else if (!seguir) { DoaDopasuj z; memset(&z, 0, sizeof z); matchFim(s, 0, &z); }
}
static void matchIniciarT(Sessao *s, int automatico, int seguir, int fino, int trecho) {
  MatchPedido *pd;
  pthread_t t;
  const Faixa *d;
  int siA, siD = -1;
  if (s->tbVideo) {
    // The file's side comes from the converter's reads (tapArquivo): closed
    // while TorBox's burned stream plays. ANDROID: the same (owner, plan B3:
    // audio match off on the burned picture, as on Tizen).
    if (!seguir) { printf("[doador] audio match off on TorBox's burned picture (the subtitle match and offset stay)\n"); fflush(stdout); }
    matchNaoComecou(s, seguir, trecho);
    return;
  }
  pthread_mutex_lock(&s->m);
  // A stretch's own refine waits while a result is not taken by the app yet.
  if (trecho >= 0 && s->mNovo) { pthread_mutex_unlock(&s->m); return; }
  if (s->mEstado == 1 || s->cancel || !s->pronto || s->audio < 0 || s->fx[s->audio].fonte != 1) {
    int ocupado = s->mEstado == 1;
    pthread_mutex_unlock(&s->m);
    if (!ocupado) matchNaoComecou(s, seguir, trecho);
    return;
  }
  s->mEstado = 1; s->mAuto = automatico; s->mFino = fino; s->mTrecho = trecho;
  pthread_mutex_unlock(&s->m);
  d = &s->fx[s->audio];
  // WHICH AUDIO (owner 18/11, doa_match_escolher): the original language on
  // both sides first; a donor without it against two of the file's tracks.
  { DoaMatchFaixa mf[TBA_FAIXAS];
    char orig[16], pl[16], pc[24];
    int i, pcn, leve, ok;
    for (i = 0; i < s->nfx; i++) {
      const Faixa *f = &s->fx[i];
      memset(&mf[i], 0, sizeof mf[i]);
      mf[i].fonte = f->fonte; mf[i].si = f->si; mf[i].canais = f->canais;
      mf[i].ok = avcodec_find_decoder(f->id) != NULL && (f->fonte == 0 || !s->fo[1].falhou);
      snprintf(mf[i].lingua, sizeof mf[i].lingua, "%s", f->lingua);
      snprintf(mf[i].codec, sizeof mf[i].codec, "%s", f->codec);
    }
    pthread_mutex_lock(&trava);
    snprintf(orig, sizeof orig, "%s", mcOrig); snprintf(pl, sizeof pl, "%s", mcLing); snprintf(pc, sizeof pc, "%s", mcCodec);
    pcn = mcCanais; leve = mcLeve;
    pthread_mutex_unlock(&trava);
    ok = doa_match_escolher(mf, s->nfx, s->audio, orig, pl, pc, pcn, leve || seguir, casaLingua, &s->mEsc);
    siA = ok ? s->mEsc.siA : matchSiArquivo(s, d);
    siD = ok ? s->mEsc.siD : -1;
    if (!ok) s->mEsc.siA2 = -1;
    if (!seguir)
      printf("[doador] match tracks: %s%s\n", ok ? s->mEsc.porque : "the file's first track",
             orig[0] ? "" : " (original language unknown)"); }
  pd = malloc(sizeof *pd);
  pthread_mutex_lock(&s->mm);
  ladoLiberar(&s->mArq2);
  if (siA < 0 || !pd || ladoPreparar(&s->mArq, siA, DTS_MATCH_MAX) < 0 || ladoPreparar(&s->mDon, siD >= 0 ? siD : d->si, DTS_MATCH_MAX) < 0 ||
      (s->mEsc.siA2 >= 0 && ladoPreparar(&s->mArq2, s->mEsc.siA2, DTS_MATCH_MAX) < 0)) {
    ladoLiberar(&s->mArq2);
    pthread_mutex_unlock(&s->mm);
    free(pd);
    pthread_mutex_lock(&s->m); s->mEstado = 0; s->mTrecho = -1; pthread_mutex_unlock(&s->m);
    matchNaoComecou(s, seguir, trecho);
    return;
  }
  // The donor side always from the generator's reads: the playing track, or
  // (another of the donor's tracks) the same downloaded bytes demuxed for it
  // too (produzir); no read of its own unless that one does not fill.
  // ANDROID: the player's extractor hands every audio track's packets of both
  // sources (nativeDoadorPacote while nativeDoadorQuer says so).
  s->mArmD = 1; s->mArqTap = 1;
  tapLimpar(s);   // what an earlier capture left queued is not this one's
  pthread_mutex_unlock(&s->mm);
  pd->s = s; pd->automatico = automatico; pd->seguir = seguir; pd->fino = fino; pd->siD = siD;
  atomic_fetch_add(&s->refs, 1);
  if (pthread_create(&t, NULL, matchFio, pd) != 0) {
    atomic_fetch_sub(&s->refs, 1); free(pd);
    tapDesligar(s);
    pthread_mutex_lock(&s->mm); s->mArmD = 0; pthread_mutex_unlock(&s->mm);
    pthread_mutex_lock(&s->m); s->mEstado = 0; s->mTrecho = -1; pthread_mutex_unlock(&s->m);
    matchNaoComecou(s, seguir, trecho);
    return;
  }
  pthread_detach(t);
  if (trecho >= 0) printf("[doador] stretch %d: its own audio refine (+-1 s around its offset)\n", trecho + 1);
  printf("[doador] match%s%s: capturing ~%d s of the file's audio %d and the donor's %d while playing%s\n",
         seguir ? " (follow)" : fino ? " (audio refine, +-1 s)" : "", automatico ? " (by itself)" : "", DTS_MATCH_SECONDS, siA,
         siD >= 0 ? siD : d->si, siD >= 0 ? " (from the donor's reads, not the playing track)" : "");
  if (s->mArq2.cap) printf("[doador] match: also the file's audio %d, scored with the first\n", s->mArq2.si);
  fflush(stdout);
}

// ---- the player's side (ANDROID): the mapping and the hooks --------------------------
// What Tizen's donor server applied per segment, as one line per stretch for
// Media3's donor period: the file's time = k * the donor's + desloc.
// Where the file has content the donor lacks (a stretch's offset greater than
// the one before it: the donor would play again what it played just before
// the edit), Tizen left the donor's packets out up to there and the segment's
// silence filled it (silencioAte, owner 18/11). Here that span is its own
// stretch: silence (origem 2), or with "Follow through the whole film"
// (DoaAbrir.seguir, Tizen's seguir) the file's own track in the donor track's
// language (origem 1; plan B1). Tizen started the silence at the first 2 s
// segment the stretch's offset was used for; with no segments it starts at
// the edit itself.
static int arqSeguir(Sessao *s) {
  int i, primeiro = -1, d = s->audio >= 0 && s->audio < s->nfx && s->fx[s->audio].fonte == 1 ? s->audio : -1;
  for (i = 0; i < s->nfx; i++) {
    const Faixa *f = &s->fx[i];
    if (f->fonte != 0 || f->modo == M_FORA) continue;
    if (primeiro < 0) primeiro = f->cid;
    if (d >= 0 && casa(f->lingua, s->fx[d].lingua)) return f->cid;
  }
  return primeiro;
}
static void mapaMontar(Sessao *s, DoaAndMapa *m) {
  double tl = tl0(s), k = s->fo[1].k;
  int i, arq = s->seguir ? arqSeguir(s) : -1;
  memset(m, 0, sizeof *m);
  m->k = k; m->arqId = -1;
  pthread_mutex_lock(&s->mpm);
  m->desloc = s->mapaN > 0 ? baseDe(s, k) + s->doadorMs / 1000.0 : s->fo[1].desloc;
  for (i = 0; i < s->mapaN && m->n + 2 <= DOA_AND_TRECHOS; i++) {
    double d = baseDe(s, k) + s->mapa[i].ms / 1000.0, ini = i ? s->mapa[i].ini : 0.0, fim = i + 1 < s->mapaN ? s->mapa[i].fim : 0.0;
    if (i > 0 && s->mapa[i].ms > s->mapa[i - 1].ms) {
      double ate = ini + (s->mapa[i].ms - s->mapa[i - 1].ms) / 1000.0;
      DoaAndTrecho *t = &m->tr[m->n++];
      t->ini = ini; t->fim = fim > 0 && ate > fim ? fim : ate; t->desloc = d; t->origem = arq >= 0 ? 1 : 2;
      if (arq >= 0) m->arqId = arq;
      ini = t->fim;
      if (fim > 0 && ini >= fim) continue;
    }
    m->tr[m->n].ini = ini; m->tr[m->n].fim = fim; m->tr[m->n].desloc = d; m->tr[m->n].origem = 0; m->n++;
  }
  pthread_mutex_unlock(&s->mpm);
  // The merged source's time (TorBox's burned picture starts at the file's video start).
  if (tl != 0.0) {
    m->desloc -= tl;
    for (i = 0; i < m->n; i++) {
      if (i) m->tr[i].ini -= tl;
      if (m->tr[i].fim > 0) m->tr[i].fim -= tl;
      m->tr[i].desloc -= tl;
    }
  }
}
static int faixaDoadorInicial(const Sessao *s) {
  int i;
  if (s->audio >= 0 && s->fx[s->audio].fonte == 1) return s->audio;
  for (i = 0; i < s->nfx; i++) if (s->fx[i].fonte == 1 && LISTADA(&s->fx[i])) return i;
  return -1;
}
// Runs what the engine left for the player, on the app's thread (the caller of
// every doa_* call): add the donor to the merged source, send the mapping,
// select the session's track.
static void despachar(Sessao *s) {
  DoaAndHooks h;
  int abrir, mapa, seek, esc, doadorOk;
  if (!s) return;
  pthread_mutex_lock(&s->m);
  if (!s->pronto || s->cancel || !(s->hAbrir || s->hMapa || s->hEscolher)) { pthread_mutex_unlock(&s->m); return; }
  abrir = s->hAbrir; mapa = s->hMapa; seek = s->hMapaSeek; esc = s->hEscolher;
  s->hAbrir = s->hMapa = s->hMapaSeek = s->hEscolher = 0;
  doadorOk = s->nfo > 1 && !s->fo[1].falhou && s->fo[1].ic;
  pthread_mutex_unlock(&s->m);
  pthread_mutex_lock(&ganchosTrava); h = ganchos; pthread_mutex_unlock(&ganchosTrava);
  if (!h.abrir && !h.mapa && !h.escolher) {
    // No player hooks yet (video_android.c sets them before doa_abrir): kept for the next call.
    static int dito;
    pthread_mutex_lock(&s->m);
    s->hAbrir |= abrir; s->hMapa |= mapa; s->hMapaSeek |= seek; s->hEscolher |= esc;
    pthread_mutex_unlock(&s->m);
    if (!dito) { dito = 1; printf("[doador] android: no player hooks yet: the donor waits\n"); fflush(stdout); }
    return;
  }
  if (abrir && doadorOk) {
    int d = faixaDoadorInicial(s), ok = 0;
    double pos = s->posApp - tl0(s);
    if (pos < 0) pos = 0;
    if (!h.abrir) printf("[doador] android: the player has no abrir hook: the donor is not added\n");
    else {
      ok = h.abrir(s->fo[1].url, s->fo[1].cab, d >= 0 ? s->fx[d].cid : -1, pos);
      printf("[doador] android: the player %s the donor to its merged source (track id %d, at %.1f s)\n", ok ? "added" : "could NOT add",
             d >= 0 ? s->fx[d].cid : -1, pos);
    }
    pthread_mutex_lock(&s->m);
    if (ok) { s->hAberto = 1; mapa = 1; esc = 1; }
    else {
      s->fo[1].falhou = 1;
      snprintf(s->fo[1].motivo, sizeof s->fo[1].motivo, "%s", "External audio: the player could not add the other version");
      // Back to the file's own track (the one asked, else its first).
      if (s->audio >= 0 && s->fx[s->audio].fonte == 1) { int a = s->audio; s->doadorPadrao = 0; escolherInicial(s, -1); esc = s->audio >= 0 && s->audio != a; }
    }
    pthread_mutex_unlock(&s->m);
    fflush(stdout);
  }
  if (mapa && s->hAberto && h.mapa) {
    DoaAndMapa m;
    int i;
    mapaMontar(s, &m);
    printf("[doador] android: mapping k %.6f, offset %+.3f s (%+d ms)%s", m.k, m.desloc, s->doadorMs,
           seek ? ", the player seeks in place" : ", the next samples carry it");
    for (i = 0; i < m.n; i++)
      printf("%s%.1f-%s s %+.3f%s", i ? ", " : "; stretches: ", m.tr[i].ini, m.tr[i].fim > 0 ? "" : "end", m.tr[i].desloc,
             m.tr[i].origem == 1 ? " (the file's own track)" : m.tr[i].origem == 2 ? " (silence)" : "");
    printf("\n");
    fflush(stdout);
    h.mapa(&m, seek);
  }
  if (esc && h.escolher) {
    int a, dId = -1, fId = -1;
    pthread_mutex_lock(&s->m);
    a = s->audio;
    if (a >= 0 && a < s->nfx) { if (s->fx[a].fonte == 1) dId = s->fx[a].cid; else fId = s->fx[a].cid; }
    pthread_mutex_unlock(&s->m);
    if (dId >= 0 && !s->hAberto) dId = -1;   // the donor is not in the merged source
    if (dId >= 0 || fId >= 0) {
      printf("[doador] android: the player selects %s track id %d\n", dId >= 0 ? "the donor's" : "the file's", dId >= 0 ? dId : fId);
      fflush(stdout);
      h.escolher(dId, fId);
    }
  }
}
void doa_android_bombear(void) { Sessao *s = pegar(); despachar(s); soltar(s); }

// ---- API ----------------------------------------------------------------------------
// The match decodes the audio of both sources: the mini-FFmpeg's decoders.
int doa_disponivel(void) {
  return avcodec_find_decoder(AV_CODEC_ID_AAC) && avcodec_find_decoder(AV_CODEC_ID_AC3) && avcodec_find_decoder(AV_CODEC_ID_EAC3) &&
         avcodec_find_decoder(AV_CODEC_ID_DTS) && av_find_input_format("matroska") != NULL;
}

int doa_abrir(const DoaAbrir *o, char *out, size_t n) {
  Sessao *s;
  pthread_t t;
  int doador;
  if (out && n) out[0] = 0;   // no URL on Android: the player builds its merged source (hooks.abrir)
  if (!o || !o->orig || !*o->orig) return 0;
  doador = o->doador && *o->doador;
  doa_fechar();
  s = calloc(1, sizeof *s);
  if (!s) return 0;
  atomic_store(&s->refs, 2);   // the API's, the preparation's
  pthread_mutex_init(&s->m, NULL); pthread_cond_init(&s->c, NULL); pthread_mutex_init(&s->mm, NULL);
  pthread_mutex_init(&s->mpm, NULL); s->mapaPos = -1; s->mTrecho = -1;
  pthread_mutex_init(&s->tm, NULL); pthread_cond_init(&s->tc, NULL);
  s->fo[0].k = s->fo[1].k = 1.0;
  s->ppmPedido = o->doador_ppm; s->seguir = o->seguir;
  if (o->doador_ppm) s->fo[1].k = 1.0 + o->doador_ppm / 1e6;
  s->audio = o->audio;
  s->abertoMs = agoraMs();
  s->kPrimeiraS = -1;
  s->tbVideo = o->tb_video ? 1 : 0;
  s->nfo = doador ? 2 : 1;
  s->fo[0].url = strdup(o->orig); s->fo[0].cab = strdup(o->cab ? o->cab : "");
  if (doador) {
    s->fo[1].url = strdup(o->doador); s->fo[1].cab = strdup(o->doador_cab ? o->doador_cab : "");
    snprintf(s->fo[1].nome, sizeof s->fo[1].nome, "%s", o->doador_nome ? o->doador_nome : "");
    s->fo[1].desloc = o->doador_ms / 1000.0; s->doadorMs = o->doador_ms;
    snprintf(s->doadorLingua, sizeof s->doadorLingua, "%s", o->doador_lingua ? o->doador_lingua : "");
    s->doadorFaixa = o->doador_faixa > 0 ? o->doador_faixa : 0;
    snprintf(s->dicaLingua, sizeof s->dicaLingua, "%s", o->dica_lingua ? o->dica_lingua : "");
    snprintf(s->dicaCodec, sizeof s->dicaCodec, "%s", o->dica_codec ? o->dica_codec : "");
    snprintf(s->dicaTitulo, sizeof s->dicaTitulo, "%s", o->dica_titulo ? o->dica_titulo : "");
    s->dicaCanais = o->dica_canais;
    s->doadorPadrao = o->doador_padrao;
  }
  if (!s->fo[0].url || !s->fo[0].cab || (doador && (!s->fo[1].url || !s->fo[1].cab))) {
    atomic_store(&s->refs, 1); soltar(s); return 0;
  }
  pthread_mutex_lock(&trava);
  atual = s;
  pthread_mutex_unlock(&trava);
  if (pthread_create(&t, NULL, preparar, s) != 0) { atomic_fetch_sub(&s->refs, 1); falhar(s, "no thread"); }
  else pthread_detach(t);
  printf("[doador] session open: %s, file audio %d%s%s%s; the player plays the file and the donor as one merged source\n",
         s->tbVideo ? "TorBox's burned video" : "the file's video", o->audio, doador ? ", donor \"" : ", no donor",
         doador ? s->fo[1].nome : "", doador ? "\"" : "");
  if (doador) printf("[doador] donor: offset %+d ms, starts on %s%s%s%s\n", o->doador_ms, s->doadorPadrao ? "its track" : "the file's track",
                     s->doadorPadrao && s->doadorLingua[0] ? " in " : "", s->doadorPadrao ? s->doadorLingua : "",
                     o->doador_ppm ? " (a speed asked)" : "");
  fflush(stdout);
  return 1;
}
void doa_fechar(void) {
  Sessao *s;
  DoaAndHooks h;
  pthread_mutex_lock(&trava);
  s = atual; atual = NULL;
  pthread_mutex_unlock(&trava);
  if (!s) return;
  s->cancel = 1;
  pthread_mutex_lock(&s->m);
  { int k; for (k = 0; k < TBA_FONTES; k++) if (s->fo[k].lt) PARAR(s->fo[k].lt); }
  if (s->mLt) PARAR(s->mLt);
  pthread_mutex_unlock(&s->m);
  tapDesligar(s);
  pthread_mutex_lock(&s->mm); s->mArmD = 0; pthread_mutex_unlock(&s->mm);
  pthread_mutex_lock(&s->m); pthread_cond_broadcast(&s->c); pthread_mutex_unlock(&s->m);
  pthread_mutex_lock(&s->tm); pthread_cond_broadcast(&s->tc); pthread_mutex_unlock(&s->tm);
  // The donor leaves the merged source (its connection with it).
  pthread_mutex_lock(&ganchosTrava); h = ganchos; pthread_mutex_unlock(&ganchosTrava);
  if (s->hAberto && h.fechar) h.fechar(s->posApp - tl0(s) > 0 ? s->posApp - tl0(s) : 0);
  printf("[doador] session closed: %s; the player's packets fed to the match: file %lld, donor %lld; donor load errors %d%s%s\n",
         s->hAberto ? "the donor left the merged source" : "the donor was not in the merged source", s->kPacotes[0], s->kPacotes[1],
         s->kErros, s->kErro[0] ? "; last: " : "", s->kErro);
  fflush(stdout);
  soltar(s);
}
int doa_ativo(void) { Sessao *s = pegar(); int v = s != NULL; soltar(s); return v; }
int doa_falhou(char *m, size_t n) {
  Sessao *s = pegar();
  int v = 0;
  if (m && n) m[0] = 0;
  if (s) { pthread_mutex_lock(&s->m); v = s->falhou; if (v && m && n) snprintf(m, n, "%s", s->motivo); pthread_mutex_unlock(&s->m); }
  soltar(s);
  return v;
}
int doa_pronto(void) { Sessao *s = pegar(); int v = s && s->pronto; despachar(s); soltar(s); return v; }
// The list's order (= the audio menu's): the donor's tracks, then the file's.
static int listaOrdem(const Sessao *s, int *idx, int max) {
  int k = 0, f, i;
  for (f = 1; f >= 0; f--)
    for (i = 0; i < s->nfx && k < max; i++) {
      if (s->fx[i].fonte != f || !LISTADA(&s->fx[i])) continue;
      if (f == 1 && (s->nfo < 2 || s->fo[1].falhou)) continue;
      idx[k++] = i;
    }
  return k;
}
int doa_rendicao_de(int ord) {
  Sessao *s = pegar();
  int v = -1, i, n, idx[TBA_FAIXAS];
  if (s && s->pronto) {
    pthread_mutex_lock(&s->m);
    n = listaOrdem(s, idx, TBA_FAIXAS);
    for (i = 0; i < n; i++) if (s->fx[idx[i]].chave == ord) { v = i; break; }
    pthread_mutex_unlock(&s->m);
  }
  soltar(s);
  return v;
}
void doa_definir_audio(int ord) {
  Sessao *s = pegar();
  int i, ok = 0;
  if (s && s->pronto) {
    pthread_mutex_lock(&s->m);
    for (i = 0; i < s->nfx; i++)
      if (s->fx[i].chave == ord && LISTADA(&s->fx[i]) && (s->fx[i].fonte == 0 || !s->fo[1].falhou)) { s->audio = i; ok = 1; }
    if (ok) s->hEscolher = 1;
    pthread_mutex_unlock(&s->m);
    if (ord >= DOA_DOADOR(0)) printf("[doador] donor audio %d is the session's track now\n", ord - DOA_DOADOR(0));
    else printf("[doador] audio %d is the session's track now\n", ord);
    // The file's own track plays from the player's own source: an audio served.
    if (ok && ord < DOA_DOADOR(0)) atomic_fetch_add(&s->pedAudio, 1);
    fflush(stdout);
    despachar(s);
  }
  soltar(s);
}
int doa_audio(void) { Sessao *s = pegar(); int v = s && s->pronto && s->audio >= 0 ? s->fx[s->audio].chave : -1; soltar(s); return v; }
// The playing file's own tracks (doador_tpk.h): its codec and channels as in
// the file (the Scan again list names them as the file has them).
int doa_faixas_arquivo(DoaRendicao *out, int max) {
  Sessao *s = pegar();
  int i, k = 0;
  if (s && s->pronto)
    for (i = 0; i < s->nfx && k < max; i++) {
      const Faixa *f = &s->fx[i];
      if (f->fonte != 0 || !avcodec_find_decoder(f->id)) continue;
      if (out) {
        DoaRendicao *r = &out[k];
        memset(r, 0, sizeof *r);
        r->chave = f->chave; r->fonte = 0; r->ord = f->ord; r->si = f->si; r->canais = f->canais;
        snprintf(r->codecFonte, sizeof r->codecFonte, "%s", f->codec);
        snprintf(r->codec, sizeof r->codec, "%s", f->codec);
        snprintf(r->lingua, sizeof r->lingua, "%s", f->lingua);
        snprintf(r->nome, sizeof r->nome, "%s", f->nome);
      }
      k++;
    }
  soltar(s);
  return k;
}
int doa_rendicoes(DoaRendicao *out, int max) {
  Sessao *s = pegar();
  int i, k = 0, n, idx[TBA_FAIXAS];
  if (s && s->pronto) {
    pthread_mutex_lock(&s->m);
    n = listaOrdem(s, idx, max < TBA_FAIXAS ? max : TBA_FAIXAS);
    for (i = 0; i < n; i++) {
      const Faixa *f = &s->fx[idx[i]];
      if (out) {
        DoaRendicao *r = &out[k];
        memset(r, 0, sizeof *r);
        r->chave = f->chave; r->fonte = f->fonte; r->ord = f->ord; r->si = f->si;
        snprintf(r->codecFonte, sizeof r->codecFonte, "%s", f->codec);
        // The player plays the track as it is (its renderer converts for the TV).
        r->canais = f->canais;
        snprintf(r->lingua, sizeof r->lingua, "%s", f->lingua);
        snprintf(r->nome, sizeof r->nome, "%s", f->nome);
        snprintf(r->codec, sizeof r->codec, "%s", f->codec);
      }
      k++;
    }
    pthread_mutex_unlock(&s->m);
  }
  soltar(s);
  return k;
}
void doa_android_desloc(int ms, int seekInPlace) {
  Sessao *s = pegar();
  if (s && s->pronto && s->nfo > 1 && !s->fo[1].falhou && s->fo[1].ic) {
    double antes;
    int seek = seekInPlace, mapa;
    // An audio refine's result (Tizen: "goes into the next segments only, no
    // seek in place", owner 18/11): no seek; any other change seeks in place.
    pthread_mutex_lock(&s->m);
    if (seek < 0) seek = !(s->finoVale && ms == s->finoMs);
    s->finoVale = 0;
    pthread_mutex_unlock(&s->m);
    // THE EDIT MAP (owner 18/11): the app's offset is the playhead stretch's.
    // A change (by hand, Scan again's result, the first audio refine) shifts
    // every stretch by it; the next segments carry it.
    pthread_mutex_lock(&s->mpm);
    mapa = s->mapaN > 0;
    if (mapa) {
      int d = ms - s->doadorMs, i, primeiro = s->fino1Pend;
      for (i = 0; i < s->mapaN; i++) s->mapa[i].ms += d;
      if (primeiro && s->mapaPos >= 0 && s->mapaPos < s->mapaN) s->mapa[s->mapaPos].refinado = 1;
      s->fino1Pend = 0;
      s->doadorMs = ms;
      s->fo[1].desloc = s->fo[0].v0 - s->fo[1].v0 * s->fo[1].k + ms / 1000.0;
      pthread_mutex_unlock(&s->mpm);
      printf("[doador] map shifted by %+d ms (%s): the playhead's stretch %+d ms, %s\n", d,
             primeiro ? "first refine" : "manual or a match", ms, seek ? "the player seeks in place" : "the next samples carry it");
    } else {
      s->fino1Pend = 0;
      antes = s->fo[1].desloc;
      s->fo[1].desloc = s->fo[0].v0 - s->fo[1].v0 * s->fo[1].k + ms / 1000.0;
      s->doadorMs = ms;
      pthread_mutex_unlock(&s->mpm);
      printf("[doador] donor offset %+d ms (its time %+.3f s = the file's, was %+.3f s): %s\n", ms,
             s->fo[1].desloc, antes, seek ? "the player seeks in place" : "the next samples carry it");
    }
    fflush(stdout);
    pedirMapa(s, seek);
    despachar(s);
  }
  soltar(s);
}
void doa_desloc(int ms) { doa_android_desloc(ms, -1); }
int doa_desloc_ms(void) { Sessao *s = pegar(); int v = s ? s->doadorMs : 0; soltar(s); return v; }
int doa_estado(char *m, size_t n) {
  Sessao *s = pegar();
  int v = 0;
  if (m && n) m[0] = 0;
  despachar(s);
  if (s && s->nfo > 1) {
    if (s->fo[1].falhou) { v = -1; if (m && n) snprintf(m, n, "%s", s->fo[1].motivo); }
    else if (s->pronto) v = 1;
  }
  soltar(s);
  return v;
}
int doa_diferenca(int *corte, int *velocidade, int *ppm) {
  Sessao *s = pegar();
  int v = 0;
  if (s) {
    pthread_mutex_lock(&s->m);
    if (s->difOk && !s->fo[1].falhou) {
      v = 1;
      if (corte) *corte = s->difCorte;
      if (velocidade) *velocidade = s->difVel;
      if (ppm) *ppm = s->difPpm;
    }
    pthread_mutex_unlock(&s->m);
  }
  soltar(s);
  return v;
}
typedef struct {
  pthread_mutex_t m;
  pthread_cond_t c;
  Leitor *e;
  int feito, vencido, prazo;
  int cancelada;                       // a newer hold-OK probe replaced this one
  atomic_int refs;
} PreVigia;
static void preSoltar(PreVigia *v) {
  if (atomic_fetch_sub(&v->refs, 1) != 1) return;
  pthread_mutex_destroy(&v->m); pthread_cond_destroy(&v->c);
  free(v);
}
static void *preVigiar(void *u) {
  PreVigia *v = u;
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  ts.tv_sec += v->prazo / 1000;
  ts.tv_nsec += (long)(v->prazo % 1000) * 1000000L;
  if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
  pthread_mutex_lock(&v->m);
  while (!v->feito)
    if (pthread_cond_timedwait(&v->c, &v->m, &ts) == ETIMEDOUT) break;
  if (!v->feito && v->e) { v->vencido = 1; PARAR(v->e); }
  pthread_mutex_unlock(&v->m);
  preSoltar(v);
  return NULL;
}
// HOLD-OK PROBE UNDER A DEADLINE (review 02/12/2026): the track list of
// another version is read under the pre-open's watchdog, and a newer probe
// cancels the one before it (the menu only shows the newest). Before, a dead
// link held C's only debrid connection (rede.c debridEntrar) for as long as
// rede.c's own timeouts, and nothing could stop it.
#ifndef DOA_SONDA_PRAZO_MS
#define DOA_SONDA_PRAZO_MS 15000
#endif
static pthread_mutex_t sondaTrava = PTHREAD_MUTEX_INITIALIZER;
static PreVigia *sondaAtual;          // the running probe (holds a reference to it)
static void sondaParar(PreVigia *v) {
  pthread_mutex_lock(&v->m);
  if (!v->feito && v->e) { v->cancelada = 1; PARAR(v->e); }
  pthread_mutex_unlock(&v->m);
}
// Starts the watchdog and makes v the running probe (the previous one is cancelled).
static void sondaVigiar(PreVigia *v) {
  PreVigia *antes;
  pthread_t t;
  atomic_fetch_add(&v->refs, 1);
  if (pthread_create(&t, NULL, preVigiar, v) == 0) pthread_detach(t); else atomic_fetch_sub(&v->refs, 1);
  atomic_fetch_add(&v->refs, 1);   // sondaAtual's
  pthread_mutex_lock(&sondaTrava);
  antes = sondaAtual; sondaAtual = v;
  if (antes) sondaParar(antes);
  pthread_mutex_unlock(&sondaTrava);
  if (antes) preSoltar(antes);     // its sondaAtual reference
}
// The probe is over: the watchdog no longer touches its reader.
static void sondaFim(PreVigia *v) {
  Leitor *e;
  pthread_mutex_lock(&v->m);
  v->feito = 1;
  pthread_cond_broadcast(&v->c);
  e = v->e; v->e = NULL;
  pthread_mutex_unlock(&v->m);
  leitorFechar(e);
  pthread_mutex_lock(&sondaTrava);
  if (sondaAtual == v) { sondaAtual = NULL; preSoltar(v); }
  pthread_mutex_unlock(&sondaTrava);
  preSoltar(v);
}
// Why the header was not read: the deadline, a newer probe, or the reader's own error.
static void sondaMotivo(PreVigia *v, char *erro, size_t n) {
  pthread_mutex_lock(&v->m);
  if (v->vencido) snprintf(erro, n, "no answer in %d s", v->prazo / 1000);
  else if (v->cancelada) snprintf(erro, n, "replaced by a newer probe");
  pthread_mutex_unlock(&v->m);
}
static PreVigia *sondaNova(void) {
  PreVigia *v = calloc(1, sizeof *v);
  if (!v) return NULL;
  pthread_mutex_init(&v->m, NULL); pthread_cond_init(&v->c, NULL);
  v->prazo = DOA_SONDA_PRAZO_MS;
  atomic_init(&v->refs, 1);
  return v;
}
typedef struct { const char *url, *cab; DoaSonda *out; int max, r; } Sonda;
static void *sondarFio(void *u) {
  Sonda *p = u;
  PreVigia *v;
  AVFormatContext *ic;
  char erro[128];
  int i, n = 0;
  rede_lateral(1);
  p->r = -1;
  if (!(v = sondaNova())) return NULL;
  if (!(v->e = leitorNovo(p->url, p->cab))) { preSoltar(v); return NULL; }
  sondaVigiar(v);
  if (leitorDemux(v->e, erro, sizeof erro) < 0) {
    sondaMotivo(v, erro, sizeof erro);
    printf("[doador] tracks of another version: did not open (%s)\n", erro);
  } else if ((ic = v->e->ic)->duration > 0 && ic->duration < (int64_t)DOA_CLIP_S * AV_TIME_BASE) {
    printf("[doador] tracks: %.0f s file, the debrid placeholder clip\n", ic->duration / 1e6);
    p->r = -3;
  } else {
    for (i = 0; i < (int)ic->nb_streams && n < p->max; i++) {
      AVStream *st = ic->streams[i];
      AVDictionaryEntry *l, *t;
      Faixa f;
      if (st->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) continue;
      memset(&f, 0, sizeof f);
      f.id = st->codecpar->codec_id; f.canais = st->codecpar->ch_layout.nb_channels;
      if (modoDe(&f) == M_FORA) continue;   // not offered by the session either
      l = av_dict_get(st->metadata, "language", NULL, 0);
      t = av_dict_get(st->metadata, "title", NULL, 0);
      memset(&p->out[n], 0, sizeof p->out[n]);
      p->out[n].si = i; p->out[n].canais = f.canais;
      snprintf(p->out[n].codec, sizeof p->out[n].codec, "%s", avcodec_get_name(f.id));
      snprintf(p->out[n].lingua, sizeof p->out[n].lingua, "%s", l && strcmp(l->value, "und") ? l->value : "");
      snprintf(p->out[n].titulo, sizeof p->out[n].titulo, "%s", t ? t->value : "");
      n++;
    }
    printf("[doador] tracks of another version: %d audio track(s) offered\n", n);
    p->r = n;
  }
  fflush(stdout);
  sondaFim(v);
  return NULL;
}
int doa_sondar(const char *url, const char *cab, DoaSonda *out, int max) {
  Sonda p;
  if (!url || !*url || !out || max <= 0) return -1;
  p.url = url; p.cab = cab ? cab : ""; p.out = out; p.max = max; p.r = -1;
  lateral(sondarFio, &p);
  return p.r;
}
typedef struct { const char *url, *cab; int prazo; char *motivo; size_t n; int r; } Pre;
static void *preabrirFio(void *u) {
  Pre *p = u;
  PreVigia *v;
  pthread_t t;
  AVFormatContext *ic;
  double t0 = agoraMs();
  char erro[128] = "";
  int r = 0, vigia;
  char *motivo = p->motivo;
  size_t n = p->n;
  rede_lateral(1);
  p->r = 0;
  if (!(v = calloc(1, sizeof *v))) { if (motivo && n) snprintf(motivo, n, "out of memory"); return NULL; }
  pthread_mutex_init(&v->m, NULL); pthread_cond_init(&v->c, NULL);
  v->prazo = p->prazo > 1000 ? p->prazo : 1000;
  atomic_init(&v->refs, 1);
  if (!(v->e = leitorNovo(p->url, p->cab))) { preSoltar(v); if (motivo && n) snprintf(motivo, n, "out of memory"); return NULL; }
  atomic_fetch_add(&v->refs, 1);
  vigia = pthread_create(&t, NULL, preVigiar, v) == 0;
  if (vigia) pthread_detach(t); else atomic_fetch_sub(&v->refs, 1);
  if (leitorDemux(v->e, erro, sizeof erro) < 0) {
    pthread_mutex_lock(&v->m);
    if (motivo && n) {
      if (v->vencido) snprintf(motivo, n, "no answer in %d s", v->prazo / 1000);
      else snprintf(motivo, n, "%s", erro);
    }
    pthread_mutex_unlock(&v->m);
  } else {
    ic = v->e->ic;
    if (ic && ic->duration > 0 && ic->duration < (int64_t)DOA_CLIP_S * AV_TIME_BASE) {
      if (motivo && n) snprintf(motivo, n, "External audio: this version is not ready on the debrid service yet (placeholder clip)");
      r = -3;
    } else r = 1;
  }
  pthread_mutex_lock(&v->m);
  v->feito = 1;
  pthread_cond_broadcast(&v->c);
  { Leitor *e = v->e; v->e = NULL;   // the watchdog no longer touches it
    pthread_mutex_unlock(&v->m);
    leitorFechar(e); }
  printf("[doador] pre-open: %s in %.0f ms%s%s\n", r == 1 ? "it answered" : r == -3 ? "the placeholder clip" : "no",
         agoraMs() - t0, r == 1 ? "" : ": ", r == 1 ? "" : (motivo ? motivo : ""));
  fflush(stdout);
  preSoltar(v);
  p->r = r;
  return NULL;
}
// PRE-OPEN: the donor's header read the way the session will (warms the
// debrid node, DNS and TLS; Media3 opens it right after over its own
// connection, which the node then answers at once).
int doa_preabrir(const char *url, const char *cab, int prazo_ms, char *motivo, size_t n) {
  Pre p;
  if (motivo && n) motivo[0] = 0;
  if (!url || !*url) { if (motivo && n) snprintf(motivo, n, "no address"); return 0; }
  p.url = url; p.cab = cab ? cab : ""; p.prazo = prazo_ms; p.motivo = motivo; p.n = n; p.r = 0;
  lateral(preabrirFio, &p);
  return p.r;
}
void doa_dopasuj(int automatico) {
  Sessao *s = pegar();
  if (s) matchIniciar(s, automatico, 0);
  soltar(s);
}
void doa_dopasuj_fino(void) {
  Sessao *s = pegar();
  if (s) matchIniciarF(s, 1, 0, 1);
  soltar(s);
}
int doa_pedidos_audio(void) { Sessao *s = pegar(); int v = s ? atomic_load(&s->pedAudio) : 0; soltar(s); return v; }
int doa_pedidos(void) { Sessao *s = pegar(); int v = s ? atomic_load(&s->pedTotal) : 0; soltar(s); return v; }
int doa_legendas(int fonte, DoaLegInfo *out, int max) {
  Sessao *s = pegar();
  int n = 0, i;
  if (s && s->pronto && fonte >= 0 && fonte < s->nfo && !s->fo[fonte].falhou)
    for (i = 0; i < s->fo[fonte].nLeg && n < max; i++) out[n++] = s->fo[fonte].leg[i];
  soltar(s);
  return n;
}
int doa_legenda_tempos(int fonte, int k, double *t, int max) {
  Sessao *s = pegar();
  int n = 0;
  if (s && s->pronto && fonte >= 0 && fonte < s->nfo && !s->fo[fonte].falhou && k >= 0 && k < s->fo[fonte].nLeg) {
    n = s->fo[fonte].leg[k].n < max ? s->fo[fonte].leg[k].n : max;
    memcpy(t, s->fo[fonte].legT[k], sizeof *t * (size_t)n);
  }
  soltar(s);
  return n;
}
// The subtitle match's line (file = k * donor + desloc) handed to the app as a
// match result: ms against the session's base at that speed, ppm the speed.
void doa_aplicar_legendas(double k, double desloc, double conf) {
  Sessao *s = pegar();
  if (s && s->pronto && s->nfo > 1 && !s->fo[1].falhou && k > 0.9 && k < 1.1) {
    DoaDopasuj r;
    memset(&r, 0, sizeof r);
    r.ms = msDe(s, desloc, k);
    r.ppm = fabs(k - 1.0) > 0.0002 ? (int)lround((k - 1.0) * 1e6) : 0;
    r.como = 6;
    pthread_mutex_lock(&s->m);
    s->legConf = conf > 0 ? conf : 0.5; s->legDesloc = baseDe(s, k) + r.ms / 1000.0;
    // The subtitles placed it: the edit map does what the follow did (owner 18/11).
    s->legMs = r.ms; s->legOk = 1; s->segAtivo = 0;
    if (s->mEstado != 1) {
      s->mRes = r; s->mEstado = 2; s->mNovo = 1; s->mAuto = 1; s->mFino = 0;
      printf("[doador] subtitle match: file = %.6f x donor %+.3f s -> offset %+d ms, speed %+d ppm (was %+d ms)\n", k, desloc, r.ms,
             r.ppm, s->doadorMs);
    } else printf("[doador] subtitle match: an audio match is running, its result waits for it\n");
    pthread_mutex_unlock(&s->m);
    fflush(stdout);
  }
  soltar(s);
}
// THE EDIT MAP (owner 18/11; doador_tpk.h).
void doa_mapa_definir(const DoaMapa *m, double pos) {
  Sessao *s = pegar();
  if (s && s->pronto && s->nfo > 1 && !s->fo[1].falhou) {
    int i, i0, d = 0, ancora;
    double k = s->fo[1].k;
    pthread_mutex_lock(&s->mpm);
    if (!m || m->n < 2 || m->n > DOA_MAPA_MAX || fabs(m->k - k) > 1e-6) {
      int tinha = s->mapaN > 0;
      if (s->mapaN) printf("[doador] edit map cleared: one offset (%+d ms)\n", s->doadorMs);
      else if (m && m->n >= 2) printf("[doador] edit map not used: its speed %.6f is not the donor's %.6f\n", m->k, k);
      s->mapaN = 0; s->mapaPos = -1; s->fino1Pend = 0;
      pthread_mutex_unlock(&s->mpm);
      fflush(stdout);
      if (tinha) { pedirMapa(s, 0); despachar(s); }
      soltar(s);
      return;
    }
    s->mapaN = m->n;
    for (i = 0; i < m->n; i++) {
      s->mapa[i].ini = i ? m->t[i].ini : -1e18; s->mapa[i].fim = i + 1 < m->n ? m->t[i].fim : 1e18;
      s->mapa[i].ms = s->mapa[i].legMs = msDe(s, m->t[i].desloc, k); s->mapa[i].refinado = 0;
    }
    i0 = trechoEm(s, pos);
    // The offset in force is not the subtitle answer any more (an audio refine
    // or a change by hand came first): the whole map follows it.
    ancora = s->legOk && s->doadorMs != s->legMs;
    if (ancora) {
      d = s->doadorMs - s->mapa[i0].ms;
      for (i = 0; i < s->mapaN; i++) s->mapa[i].ms += d;
      s->mapa[i0].refinado = 1;
    }
    s->fino1Pend = 0;
    s->mapaPos = i0; s->posApp = pos;
    if (s->mapa[i0].ms != s->doadorMs) { s->doadorMs = s->mapa[i0].ms; s->segEvento = 5; s->segMs = s->doadorMs; }
    s->fo[1].desloc = baseDe(s, k) + s->doadorMs / 1000.0;
    s->segAtivo = 0;
    printf("[doador] edit map in force: %d stretches", s->mapaN);
    for (i = 0; i < s->mapaN; i++)
      printf("%s%.0f-%.0f s %+d ms", i ? ", " : ": ", i ? s->mapa[i].ini : 0.0, i + 1 < s->mapaN ? s->mapa[i].fim : s->fo[0].dur, s->mapa[i].ms);
    printf("; the playhead (%.1f s) in stretch %d\n", pos, i0 + 1);
    if (ancora) printf("[doador] map shifted by %+d ms (the offset in force, %+d ms, came after the subtitle answer %+d ms)\n", d, s->doadorMs, s->legMs);
    pthread_mutex_unlock(&s->mpm);
    fflush(stdout);
    // Tizen: an edit is a donor seek between two segments, the TV player
    // never seeks for it. Here: Media3's donor period maps per stretch.
    pedirMapa(s, 0);
    despachar(s);
  }
  soltar(s);
}
void doa_posicao(double pos) {
  Sessao *s = pegar();
  if (s) {
    pthread_mutex_lock(&s->mpm);
    s->posApp = pos;
    if (s->mapaN > 0) {
      int i = trechoEm(s, pos);
      if (i != s->mapaPos) {
        s->mapaPos = i;
        printf("[doador] the playhead (%.1f s) is in stretch %d (%.0f-%.0f s): %+d ms%s\n", pos, i + 1, i ? s->mapa[i].ini : 0.0,
               i + 1 < s->mapaN ? s->mapa[i].fim : s->fo[0].dur, s->mapa[i].ms, s->mapa[i].refinado > 0 ? ", refined" : "");
        if (s->mapa[i].ms != s->doadorMs) {
          s->doadorMs = s->mapa[i].ms; s->segEvento = 5; s->segMs = s->doadorMs;
          s->fo[1].desloc = baseDe(s, s->fo[1].k) + s->doadorMs / 1000.0;
        }
        fflush(stdout);
      }
    }
    pthread_mutex_unlock(&s->mpm);
    // THE FOLLOW's next look: Tizen started it when the generator read the
    // donor past segProx; on Android the player's donor packets do it
    // (doa_android_pacote), and the playhead here too when the app sends it.
    if (s->pronto && s->segAtivo && !s->legOk && !s->mapaN && !s->mEstado && pos >= s->segProx) matchIniciar(s, 1, 1);
    despachar(s);
  }
  soltar(s);
}
int doa_mapa_trecho(double pos, double *ini, double *fim, int *refinado) {
  Sessao *s = pegar();
  int v = -1;
  if (s) {
    pthread_mutex_lock(&s->mpm);
    if (s->mapaN > 0) {
      v = trechoEm(s, pos);
      if (ini) *ini = v ? s->mapa[v].ini : -1e18;
      if (fim) *fim = v + 1 < s->mapaN ? s->mapa[v].fim : s->fo[0].dur;
      if (refinado) *refinado = s->mapa[v].refinado;
    }
    pthread_mutex_unlock(&s->mpm);
  }
  soltar(s);
  return v;
}
void doa_dopasuj_fino_trecho(int trecho) {
  Sessao *s = pegar();
  if (s && trecho >= 0) matchIniciarT(s, 1, 0, 1, trecho);
  soltar(s);
}
int doa_dopasuj_resultado(DoaDopasuj *out, int *automatico) {
  Sessao *s = pegar();
  int v = 0;
  if (s) {
    despachar(s);
    pthread_mutex_lock(&s->m);
    if (s->mNovo) {
      s->mNovo = 0;
      v = s->mEstado == 2 ? 1 : -1;
      if (out) *out = s->mRes;
      if (automatico) *automatico = s->mAuto;
      // An audio refine's offset (como 7): its doa_desloc does not seek.
      if (v > 0 && s->mRes.como == 7) { s->finoVale = 1; s->finoMs = s->mRes.ms; }
      s->mEstado = 0;
    }
    pthread_mutex_unlock(&s->m);
  }
  soltar(s);
  return v;
}
int doa_doador_saude(int *lento) {
  Sessao *s = pegar();
  int v = 0;
  if (lento) *lento = 0;
  if (s) {
    pthread_mutex_lock(&s->m);
    v = s->dSemResposta == 1; if (v) s->dSemResposta = 2;
    if (lento && s->dLento >= 2 && !s->dLentoDito) { *lento = 1; s->dLentoDito = 1; }
    pthread_mutex_unlock(&s->m);
  }
  soltar(s);
  return v;
}
int doa_dopasuj_ativo(void) { Sessao *s = pegar(); int v = s && s->mEstado == 1; soltar(s); return v; }
int doa_seguir_evento(int *ms) {
  Sessao *s = pegar();
  int v = 0;
  if (s) {
    despachar(s);
    pthread_mutex_lock(&s->m);
    v = s->segEvento; s->segEvento = 0;
    if (v && ms) *ms = s->segMs;
    pthread_mutex_unlock(&s->m);
  }
  soltar(s);
  return v;
}
void doa_log(void) {
  Sessao *s = pegar();
  if (s) {
    int k;
    despachar(s);
    printf("[doador] 10s: %s; android: donor %s, loader %d kB/s, last byte %lld ms ago, load errors %d, first sample %s%.3f s, "
           "renderer %s; reports %d (audio %d)\n",
           s->pronto ? "ready" : s->falhou ? "failed" : "preparing",
           s->hAberto ? "in the merged source" : "not in the merged source", s->kKbs, s->kSemByteMs, s->kErros,
           s->kPrimeiraS < 0 ? "none" : "at ", s->kPrimeiraS < 0 ? 0.0 : s->kPrimeiraS,
           !s->kRender ? "not started" : s->kPcm ? "PCM" : "bitstream", atomic_load(&s->pedTotal), atomic_load(&s->pedAudio));
    // The spike's questions (owner 15/11), what Android knows of them: the
    // header readers (Media3's connections are counted by MediaHttpBudget).
    printf("[doador] 10s readers: ");
    for (k = 0; k < s->nfo; k++)
      printf("%s%s %s, %ld range(s) %lld KB, gave back %ld", k ? "; " : "", k ? "donor" : "file",
             s->fo[k].falhou ? "failed" : !s->fo[k].ic ? "closed" : s->fo[k].conectada ? "connected" : "released",
             s->fo[k].lt ? s->fo[k].lt->pedidos : 0L, s->fo[k].lt ? s->fo[k].lt->lidos / 1024 : 0LL, s->fo[k].nSoltas);
    printf("; match packets file %lld donor %lld, dropped %lld (queue full)%s", s->kPacotes[0], s->kPacotes[1], s->tDescartes,
           s->mEstado == 1 ? " (capturing)" : "");
    if (s->nfo > 1) printf("; donor offset %+d ms", s->doadorMs);
    printf("\n");
    fflush(stdout);
  }
  soltar(s);
}

// ---- Kotlin -> C (the JNI bodies) ---------------------------------------------------
// The follow's next look is due when the donor is read past segProx (Tizen's
// doadorOuvir): while it is armed the player's packets come too.
static int seguirArmado(const Sessao *s) { return s->segAtivo && !s->legOk && !s->mapaN && !s->mEstado; }
int doa_android_quer(void) {
  Sessao *s = pegar();
  int v = s && s->pronto && ((s->mEstado == 1 && (s->mArqTap || s->mArmD)) || seguirArmado(s));
  soltar(s);
  return v;
}
// One compressed audio packet as the player's extractor demuxed it: the
// session's own header-opened context gives its stream (matched by container
// track id) and codec parameters.
void doa_android_pacote(int fonte, int trackId, int64_t ptsUs, const uint8_t *data, int n) {
  Sessao *s;
  AVFormatContext *ic;
  AVStream *st = NULL;
  int i, si = -1;
  if (fonte < 0 || fonte >= TBA_FONTES) return;
  s = pegar();
  if (!s || !s->pronto) { soltar(s); return; }
  // The donor's audio read by the player: what Tizen counted as its audio
  // requests (video_android.c's 15 s "no donor audio read" check).
  if (fonte == 1) atomic_fetch_add(&s->pedAudio, 1);
  atomic_fetch_add(&s->pedTotal, 1);
  // Tizen's doadorOuvir: the follow's next look when the donor is read past it.
  if (fonte == 1 && seguirArmado(s) && s->nfo > 1 && ptsUs != INT64_MIN &&
      ptsUs / 1e6 * s->fo[1].k + s->fo[1].desloc >= s->segProx)
    matchIniciar(s, 1, 1);
  if (!data || n <= 0 || fonte >= s->nfo || !(fonte ? s->mArmD : s->mArqTap) || !(ic = s->fo[fonte].ic)) { soltar(s); return; }
  for (i = 0; i < (int)ic->nb_streams; i++)
    if (ic->streams[i]->id == trackId && ic->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) { si = i; st = ic->streams[i]; break; }
  // Only the streams a side captures (the player hands every audio track).
  if (si < 0 || !(fonte ? si == s->mDon.si : si == s->mArq.si || (s->mArq2.cap && si == s->mArq2.si))) { soltar(s); return; }
  (void)st;
  // Copied into the queue and back to the player: the tap's thread decodes.
  { uint8_t *d = av_malloc((size_t)n + AV_INPUT_BUFFER_PADDING_SIZE);
    if (d) {
      memcpy(d, data, (size_t)n);
      memset(d + n, 0, AV_INPUT_BUFFER_PADDING_SIZE);
      pthread_mutex_lock(&s->tm);
      while (s->tN && (s->tN >= TAP_MAX || s->tBytes + n > TAP_BYTES)) {   // full: the oldest goes
        s->tBytes -= s->tfila[s->tIni].n; av_free(s->tfila[s->tIni].d);
        s->tIni = (s->tIni + 1) % TAP_MAX; s->tN--; s->tDescartes++;
      }
      { int k = (s->tIni + s->tN) % TAP_MAX;
        s->tfila[k].fonte = fonte; s->tfila[k].si = si; s->tfila[k].pts = ptsUs; s->tfila[k].d = d; s->tfila[k].n = n;
        s->tN++; s->tBytes += n; }
      if (!s->tVivo && !s->cancel) {
        pthread_t t;
        atomic_fetch_add(&s->refs, 1);
        if (pthread_create(&t, NULL, tapFio, s) == 0) { pthread_detach(t); s->tVivo = 1; }
        else atomic_fetch_sub(&s->refs, 1);
      }
      pthread_cond_signal(&s->tc);
      pthread_mutex_unlock(&s->tm);
    } }
  soltar(s);
}
// The player's reports on the donor (contract: 1 prepared, 2 first sample,
// 3 load error, 4 health, 5 renderer started). Never a hook from here (the
// player's threads): the app hears through doa_doador_saude as on Tizen.
void doa_android_evento(int tipo, int a, int64_t b, const char *texto) {
  Sessao *s = pegar();
  if (!s) return;
  atomic_fetch_add(&s->pedTotal, 1);
  pthread_mutex_lock(&s->m);
  switch (tipo) {
    case 1:
      s->kPreparado = 1;
      printf("[doador] android: the player prepared the merged source in %.0f ms after the session opened\n", agoraMs() - s->abertoMs);
      break;
    case 2:
      atomic_fetch_add(&s->pedAudio, 1);
      s->kPrimeiraS = b / 1e6;
      printf("[doador] android: the donor's first sample at %.3f s of the file's time (the picture's start %.3f s)\n", s->kPrimeiraS,
             s->fo[0].v0 - tl0(s));
      break;
    case 3:
      // Tizen: three of its segments failed in a row. Media3 retried the
      // load already and the file plays on its own audio: one is enough.
      s->kErros++;
      snprintf(s->kErro, sizeof s->kErro, "%s", texto ? texto : "");
      if (++s->dFalhas >= 1 && !s->dSemResposta) {
        s->dSemResposta = 1;
        printf("[doador] the donor does not respond (the player's load error: %s)\n", s->kErro);
      }
      break;
    case 4: {
      // Slower than the picture: Tizen counted a 2 s segment over 10 s, twice.
      // Media3 downloads the donor's whole file (its picture too), so it must
      // come at least at its size / its length while its loader is busy (a
      // byte in the last 2 s): two such reports 10 s apart say it is slow.
      double precisa = s->fo[1].tam > 0 && s->fo[1].dur > 0 ? s->fo[1].tam / s->fo[1].dur / 1024.0 : 0;
      s->kKbs = a; s->kSemByteMs = b;
      // The donor's loader brought bytes: its audio is being read.
      if (a > 0) atomic_fetch_add(&s->pedAudio, 1);
      if (precisa > 0 && b >= 0 && b < 2000 && a >= 0 && a < precisa) {
        if (!s->dLentoEm) s->dLentoEm = agoraMs();
        else if (agoraMs() - s->dLentoEm >= 10000.0 && s->dLento < 2) {
          s->dLento = 2;
          printf("[doador] the donor downloads too slowly (%d kB/s, it needs %.0f kB/s, twice 10 s apart)\n", a, precisa);
        }
      } else s->dLentoEm = 0;
      if (s->dFalhas && b >= 0 && b < 2000) s->dFalhas = 0;
      break; }
    case 5:
      atomic_fetch_add(&s->pedAudio, 1);
      s->kRender = 1; s->kPcm = a ? 1 : 0;
      printf("[doador] android: the donor's audio renderer started (%s)\n", a ? "PCM" : "bitstream");
      break;
    default: break;
  }
  pthread_mutex_unlock(&s->m);
  fflush(stdout);
  soltar(s);
}
#endif

// ---- JNI (Kotlin -> C), NvPlayer's static natives ----------------------------------
#include <jni.h>
JNIEXPORT void JNICALL Java_space_nuvio_nativelegacy_NvPlayer_nativeDoadorPacote(JNIEnv *env, jclass cls, jint fonte, jint trackId,
                                                                                jlong ptsUs, jbyteArray data, jint n) {
  uint8_t *b;
  jsize len;
  (void)cls;
  if (!data || n <= 0) return;
  if (!doa_android_quer()) {   // nobody capturing: counted, dropped before the copy
    if (fonte == 1) doa_android_pacote(fonte, trackId, (int64_t)ptsUs, NULL, 0);
    return;
  }
  len = (*env)->GetArrayLength(env, data);
  if (n > len) n = len;
  if (n <= 0 || !(b = malloc((size_t)n))) return;
  (*env)->GetByteArrayRegion(env, data, 0, n, (jbyte *)b);
  if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
  else doa_android_pacote(fonte, trackId, (int64_t)ptsUs, b, n);
  free(b);
}
JNIEXPORT void JNICALL Java_space_nuvio_nativelegacy_NvPlayer_nativeDoadorEvento(JNIEnv *env, jclass cls, jint tipo, jint a, jlong b,
                                                                                jstring texto) {
  const char *t = texto ? (*env)->GetStringUTFChars(env, texto, NULL) : NULL;
  (void)cls;
  doa_android_evento(tipo, a, (int64_t)b, t ? t : "");
  if (t) (*env)->ReleaseStringUTFChars(env, texto, t);
}
JNIEXPORT jboolean JNICALL Java_space_nuvio_nativelegacy_NvPlayer_nativeDoadorQuer(JNIEnv *env, jclass cls) {
  (void)env; (void)cls;
  return doa_android_quer() ? JNI_TRUE : JNI_FALSE;
}

#elif defined(NV_ANDROID)
// An APK without the thumbnail FFmpeg: no donor (doador_tpk.c's stubs say
// doa_disponivel() == 0); the natives exist so Kotlin never misses them.
#include <jni.h>
JNIEXPORT void JNICALL Java_space_nuvio_nativelegacy_NvPlayer_nativeDoadorPacote(JNIEnv *env, jclass cls, jint fonte, jint trackId,
                                                                                jlong ptsUs, jbyteArray data, jint n) {
  (void)env; (void)cls; (void)fonte; (void)trackId; (void)ptsUs; (void)data; (void)n;
}
JNIEXPORT void JNICALL Java_space_nuvio_nativelegacy_NvPlayer_nativeDoadorEvento(JNIEnv *env, jclass cls, jint tipo, jint a, jlong b,
                                                                                jstring texto) {
  (void)env; (void)cls; (void)tipo; (void)a; (void)b; (void)texto;
}
JNIEXPORT jboolean JNICALL Java_space_nuvio_nativelegacy_NvPlayer_nativeDoadorQuer(JNIEnv *env, jclass cls) {
  (void)env; (void)cls;
  return JNI_FALSE;
}
#endif
