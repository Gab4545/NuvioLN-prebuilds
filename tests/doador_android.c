// Host test of the Android donor engine (src/dts/doador_android.c): see
// tests/doador_android.sh. The network is local files; the player is this
// test: it records the hooks and feeds the packets Kotlin's tap would.
#include "dts/doador_android.h"
#include <libavformat/avformat.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

// ---- rede stubs: Range reads of local files ----
static int nPedidos;
char *rede_baixar_trecho64_final(const char *url, const char *headers, int64_t start, int64_t end, long *size, int64_t *total,
                                 int *status, volatile int *cancelled, char *final, int *cross) {
  FILE *f;
  int64_t t;
  char *b;
  (void)headers;
  if (final) final[0] = 0;
  if (cross) *cross = 0;
  *size = 0; *status = 0;
  // A dead node: no answer until the read is cancelled (as rede.c's progress callback; 30 s cap).
  if (strstr(url, "pendurado")) {
    for (int w = 0; w < 30000 && !(cancelled && __atomic_load_n(cancelled, __ATOMIC_RELAXED)); w += 5) usleep(5000);
    return NULL;
  }
  if (!strncmp(url, "file://", 7)) url += 7;
  if (!(f = fopen(url, "rb"))) { *status = 404; return NULL; }
  fseeko(f, 0, SEEK_END); t = ftello(f);
  if (total) *total = t;
  if (start >= t || end < start) { fclose(f); *status = 416; return NULL; }
  if (end >= t) end = t - 1;
  b = malloc((size_t)(end - start + 1));
  fseeko(f, start, SEEK_SET);
  *size = (long)fread(b, 1, (size_t)(end - start + 1), f);
  fclose(f);
  *status = 206;
  __atomic_add_fetch(&nPedidos, 1, __ATOMIC_RELAXED);
  return b;
}
void rede_lateral(int sim) { (void)sim; }

static double agoraMs(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static double sondaVelhaFim;
static void *sondaVelha(void *u) { DoaSonda q[8]; doa_sondar((const char *)u, "", q, 8); sondaVelhaFim = agoraMs(); return NULL; }

// ---- the player (hooks) ----
static int nAbrir, nFechar, nMapa, nEscolher, abrirId = -2, escD = -2, escA = -2, ultSeek = -1, abrirOk = 1;
static char abrirUrl[512];
static DoaAndMapa ultMapa;
static int hAbrir(const char *url, const char *cab, int id, double pos) {
  (void)cab; (void)pos;
  nAbrir++; abrirId = id; snprintf(abrirUrl, sizeof abrirUrl, "%s", url);
  return abrirOk;
}
static void hFechar(double pos) { (void)pos; nFechar++; }
static void hMapa(const DoaAndMapa *m, int seek) { nMapa++; ultMapa = *m; ultSeek = seek; }
static void hEscolher(int d, int a) { nEscolher++; escD = d; escA = a; }

static int falhas;
#define CONFERE(c, ...) do { if (c) printf("ok   "); else { printf("FAIL "); falhas++; } printf(__VA_ARGS__); printf("\n"); } while (0)

static char dir[400];
static const char *caminho(const char *n) { static char b[4][512]; static int k; k = (k + 1) % 4; snprintf(b[k], sizeof b[k], "file://%s/%s", dir, n); return b[k]; }

static int esperarPronto(void) {
  for (int i = 0; i < 400; i++) { if (doa_pronto()) return 1; char m[160]; if (doa_falhou(m, sizeof m)) { printf("     failed: %s\n", m); return 0; } usleep(50000); }
  return 0;
}
// Kotlin's tap: the audio packets of one source from `de` to `ate` (s, its own time).
static void alimentar(int fonte, const char *nome, double de, double ate) {
  AVFormatContext *ic = NULL;
  AVPacket *p = av_packet_alloc();
  char c[512];
  snprintf(c, sizeof c, "%s/%s", dir, nome);
  if (avformat_open_input(&ic, c, NULL, NULL) < 0) { printf("     cannot open %s\n", c); return; }
  avformat_find_stream_info(ic, NULL);
  // Media3's Format.id: Matroska's TrackNumber (FFmpeg's muxer numbers the
  // tracks in order; its demuxer leaves AVStream->id at 0), MP4's track_ID.
  int mkv = strstr(ic->iformat->name, "matroska") != NULL;
  if (de > 0) av_seek_frame(ic, -1, (int64_t)(de * AV_TIME_BASE), AVSEEK_FLAG_BACKWARD);
  while (av_read_frame(ic, p) >= 0) {
    AVStream *st = ic->streams[p->stream_index];
    if (st->codecpar->codec_type == AVMEDIA_TYPE_AUDIO && p->pts != AV_NOPTS_VALUE) {
      double t = p->pts * av_q2d(st->time_base);
      if (t > ate) { av_packet_unref(p); break; }
      if (t >= de && doa_android_quer())
        doa_android_pacote(fonte, mkv ? st->index + 1 : st->id, av_rescale_q(p->pts, st->time_base, (AVRational){1, 1000000}), p->data, p->size);
    }
    av_packet_unref(p);
  }
  av_packet_free(&p);
  avformat_close_input(&ic);
}
static int esperarMatch(DoaDopasuj *r) {
  int au = 0;
  for (int i = 0; i < 1200; i++) { int v = doa_dopasuj_resultado(r, &au); if (v) return v; usleep(50000); }
  return 0;
}

int main(int argc, char **argv) {
  DoaAndHooks h = { hAbrir, hFechar, hMapa, hEscolher };
  DoaRendicao r[16];
  DoaLegInfo li[8];
  DoaSonda so[8];
  DoaDopasuj res;
  DoaAbrir o;
  char m[160];
  int n, i, nd = 0, na = 0, v;
  if (argc < 2) return 2;
  snprintf(dir, sizeof dir, "%s", argv[1]);
  setvbuf(stdout, NULL, _IOLBF, 0);
  doa_android_hooks(&h);

  CONFERE(doa_disponivel() == 1, "doa_disponivel: the FFmpeg has the match's decoders");
  n = doa_sondar(caminho("doador.mkv"), "", so, 8);
  CONFERE(n == 2 && !strcmp(so[0].lingua, "eng") && !strcmp(so[1].lingua, "ita"), "doa_sondar: the donor's 2 audio tracks (%d)", n);
  CONFERE(doa_sondar(caminho("clip.mkv"), "", so, 8) == -3, "doa_sondar: the placeholder clip is -3");
  CONFERE(doa_sondar(caminho("nada.mkv"), "", so, 8) == -1, "doa_sondar: a missing file is -1");
  CONFERE(doa_sondar(caminho("sem_faixas.mkv"), "", so, 8) <= 0, "doa_sondar: a header with no stream lists nothing");
  // The hold-OK probe on a dead link gives up at its deadline (DOA_SONDA_PRAZO_MS, 2 s here), and a
  // newer probe cancels the one still waiting (review 02/12/2026: it held C's debrid connection).
  { double t0 = agoraMs(), tB; pthread_t t;
    n = doa_sondar(caminho("pendurado.mkv"), "", so, 8);
    CONFERE(n == -1 && agoraMs() - t0 < DOA_SONDA_PRAZO_MS + 1500, "doa_sondar: a dead link gives up at the deadline (%.0f ms)", agoraMs() - t0);
    sondaVelhaFim = 0;
    pthread_create(&t, NULL, sondaVelha, (void *)caminho("pendurado.mkv"));
    usleep(300 * 1000);
    tB = agoraMs();
    n = doa_sondar(caminho("doador.mkv"), "", so, 8);
    pthread_join(t, NULL);
    CONFERE(n == 2 && sondaVelhaFim - tB < 1000, "doa_sondar: a newer probe cancels the waiting one (%.0f ms; %d tracks)", sondaVelhaFim - tB, n); }
  CONFERE(doa_preabrir(caminho("doador.mkv"), "", 5000, m, sizeof m) == 1, "doa_preabrir: the donor answered");

  // ---- the session ----
  memset(&o, 0, sizeof o);
  o.orig = caminho("arquivo.mkv"); o.cab = "";
  o.doador = caminho("doador.mkv"); o.doador_cab = ""; o.doador_nome = "Test donor";
  o.doador_lingua = "eng"; o.doador_padrao = 1; o.audio = 0;
  m[0] = 'x';
  CONFERE(doa_abrir(&o, m, sizeof m) == 1 && m[0] == 0, "doa_abrir: session open, no URL");
  CONFERE(esperarPronto(), "the session prepares");
  CONFERE(doa_estado(m, sizeof m) == 1, "doa_estado: the donor is offered");
  CONFERE(nAbrir == 1 && abrirId == 2 && strstr(abrirUrl, "doador.mkv"), "hooks.abrir once with the donor's eng track (TrackNumber %d)", abrirId);
  CONFERE(nMapa >= 1 && ultMapa.n == 0 && fabs(ultMapa.k - 1.0) < 1e-9 && fabs(ultMapa.desloc) < 0.05 && ultSeek == 0,
          "hooks.mapa: one offset %+.3f s, k %.6f, no seek", ultMapa.desloc, ultMapa.k);
  CONFERE(nEscolher >= 1 && escD == abrirId && escA == -1, "hooks.escolher: the donor's eng track (%d, %d)", escD, escA);
  n = doa_rendicoes(r, 16);
  for (i = 0; i < n; i++) { if (r[i].fonte == 1) { nd++; if (na) nd = -99; } else na++; }
  CONFERE(n == 4 && nd == 2 && na == 2 && r[0].chave == DOA_DOADOR(0) && r[2].chave == 0, "doa_rendicoes: donor tracks first, then the file's (%d)", n);
  CONFERE(doa_audio() == DOA_DOADOR(0) && doa_rendicao_de(DOA_DOADOR(1)) == 1 && doa_rendicao_de(1) == 3, "doa_audio / doa_rendicao_de");
  CONFERE(doa_faixas_arquivo(r, 16) == 2, "doa_faixas_arquivo: the file's 2 tracks");
  { int c = 0, vel = 0, ppm = 0;
    CONFERE(doa_diferenca(&c, &vel, &ppm) == 1 && c >= 1 && c <= 2 && vel == 0 && ppm == 0, "doa_diferenca: cut %d s, speed %d, ppm %d", c, vel, ppm); }

  // ---- subtitle indexes ----
  { int a = doa_legendas(0, li, 8), b = doa_legendas(1, li + 4, 4);
    static double ta[400], tb[400];
    int na2 = a ? doa_legenda_tempos(0, 0, ta, 400) : 0, nb2 = b ? doa_legenda_tempos(1, 0, tb, 400) : 0;
    CONFERE(a == 1 && b == 1 && li[0].n >= 20 && li[4].n >= 20, "subtitle indexes: file %d track(s) (%d points), donor %d (%d points)", a,
            a ? li[0].n : 0, b, b ? li[4].n : 0);
    CONFERE(na2 > 0 && nb2 > 0 && fabs(tb[0] - ta[0] - 1.5) < 0.01, "subtitle times: the donor's first line %.3f s, the file's %.3f s",
            nb2 ? tb[0] : 0, na2 ? ta[0] : 0);
    // doadorleg's answer (file = k * donor + desloc), from these indexes.
    { double d[400]; int k = na2 < nb2 ? na2 : nb2;
      for (i = 0; i < k; i++) d[i] = ta[i] - tb[i];
      doa_aplicar_legendas(1.0, k ? d[k / 2] : 0, 0.9); } }
  v = doa_dopasuj_resultado(&res, NULL);
  CONFERE(v == 1 && res.como == 6 && abs(res.ms + 1500) <= 5, "subtitle match handed as a result: %+d ms (como %d)", res.ms, res.como);
  n = nMapa;
  doa_desloc(res.ms);
  CONFERE(nMapa == n + 1 && fabs(ultMapa.desloc + 1.5) < 0.01 && ultSeek == 1, "doa_desloc: the subtitle offset reaches hooks.mapa (%+.3f s, seek %d)",
          ultMapa.desloc, ultSeek);
  // ---- the edit map: a second stretch where the file has 1 s the donor lacks ----
  { DoaMapa mp;
    memset(&mp, 0, sizeof mp);
    mp.n = 2; mp.k = 1.0;
    mp.t[0].ini = 0; mp.t[0].fim = 40; mp.t[0].desloc = -1.5;
    mp.t[1].ini = 40; mp.t[1].fim = 90; mp.t[1].desloc = -0.5;
    doa_mapa_definir(&mp, 10.0);
    CONFERE(ultMapa.n == 3 && ultSeek == 0 && ultMapa.tr[0].fim == 40 && fabs(ultMapa.tr[0].desloc + 1.5) < 1e-6 &&
            ultMapa.tr[1].origem == 2 && fabs(ultMapa.tr[1].ini - 40) < 1e-6 && fabs(ultMapa.tr[1].fim - 41) < 1e-6 &&
            ultMapa.tr[2].origem == 0 && fabs(ultMapa.tr[2].desloc + 0.5) < 1e-6 && ultMapa.tr[2].fim <= 0,
            "edit map: %d stretches (%.0f-%.0f %+.1f, %.0f-%.0f silence, %.0f-end %+.1f), no seek", ultMapa.n, ultMapa.tr[0].ini,
            ultMapa.tr[0].fim, ultMapa.tr[0].desloc, ultMapa.tr[1].ini, ultMapa.tr[1].fim, ultMapa.tr[2].ini, ultMapa.tr[2].desloc);
    doa_posicao(50.0);
    { int ev, ms = 0; ev = doa_seguir_evento(&ms); CONFERE(ev == 5 && ms == -500, "the playhead in stretch 2: event %d, %+d ms", ev, ms); }
    doa_posicao(10.0); doa_seguir_evento(NULL);
    doa_mapa_definir(NULL, 10.0);
    CONFERE(ultMapa.n == 0, "edit map cleared: one offset again"); }

  // ---- the audio match on the player's packets (near search) ----
  doa_desloc(-1200);
  doa_dopasuj(0);
  CONFERE(doa_dopasuj_ativo() && doa_android_quer(), "a match captures: nativeDoadorQuer is 1");
  alimentar(0, "arquivo.mkv", 10.0, 56.0);
  alimentar(1, "doador.mkv", 11.5, 57.5);
  v = esperarMatch(&res);
  CONFERE(v == 1 && abs(res.ms + 1500) <= 50 && res.como == 1, "audio match (near, live packets): %+d ms (como %d), known -1500", res.ms, res.como);
  CONFERE(!doa_android_quer(), "the capture is over: nativeDoadorQuer is 0");
  // ---- the wide search: the donor read on its own over the reader ----
  doa_desloc(30000);
  n = nPedidos;
  doa_dopasuj(0);
  alimentar(0, "arquivo.mkv", 10.0, 56.0);
  alimentar(1, "doador.mkv", 0.0, 46.0);
  v = esperarMatch(&res);
  CONFERE(v == 1 && abs(res.ms + 1500) <= 50 && res.como == 3 && nPedidos > n,
          "audio match (+-60 s, a capture over the file reader, %d ranges): %+d ms (como %d), known -1500", nPedidos - n, res.ms, res.como);
  doa_desloc(res.ms);
  // ---- the audio refine: its offset is not a seek ----
  doa_desloc(-1350);
  doa_dopasuj_fino();
  alimentar(0, "arquivo.mkv", 20.0, 66.0);
  alimentar(1, "doador.mkv", 21.5, 67.5);
  v = esperarMatch(&res);
  CONFERE(v == 1 && res.como == 7 && abs(res.ms + 1500) <= 50, "audio refine: %+d ms (como %d)", res.ms, res.como);
  doa_desloc(res.ms);
  CONFERE(ultSeek == 0 && fabs(ultMapa.desloc - res.ms / 1000.0) < 1e-6, "the refine's offset reaches hooks.mapa without a seek");
  doa_desloc(res.ms + 100);
  CONFERE(ultSeek == 1, "a hand change seeks in place");
  // ---- health ----
  { int lento = 0;
    doa_android_evento(2, 0, 1500000, "");
    doa_android_evento(5, 1, 0, "");
    CONFERE(doa_pedidos_audio() >= 2, "the player's reports count as audio served");
    doa_android_evento(3, 0, 0, "HTTP 503");
    CONFERE(doa_doador_saude(&lento) == 1 && doa_doador_saude(&lento) == 0, "a donor load error: it does not respond (said once)"); }
  doa_log();
  i = nFechar;
  doa_fechar();
  CONFERE(nFechar == i + 1 && !doa_ativo(), "doa_fechar: the donor leaves the merged source");

  // ---- PAL: the speed from the frame rates ----
  memset(&o, 0, sizeof o);
  o.orig = caminho("arquivo.mkv"); o.cab = ""; o.doador = caminho("pal.mp4"); o.doador_cab = ""; o.doador_padrao = 1;
  nMapa = 0;
  doa_abrir(&o, NULL, 0);
  CONFERE(esperarPronto(), "PAL session prepares");
  { int c = 0, vel = 0, ppm = 0;
    double k = 25.0 / (24000.0 / 1001.0);
    doa_diferenca(&c, &vel, &ppm);
    CONFERE(vel == 1 && abs(ppm - (int)lround((k - 1) * 1e6)) <= 5 && abs(c) <= 1, "doa_diferenca: speed %d, %+d ppm, cut %d s", vel, ppm, c);
    CONFERE(nMapa >= 1 && fabs(ultMapa.k - k) < 1e-5, "PAL: hooks.mapa k %.6f (25/23.976 = %.6f)", ultMapa.k, k);
    CONFERE(abrirId == 2 && escD == 2, "PAL (MP4): the donor's track id is its track_ID (%d)", abrirId); }
  doa_fechar();

  // ---- "Follow through the whole film": the stretch the donor lacks plays the file's own track ----
  memset(&o, 0, sizeof o);
  o.orig = caminho("arquivo.mkv"); o.cab = ""; o.doador = caminho("doador.mkv"); o.doador_cab = ""; o.doador_padrao = 1;
  o.doador_lingua = "eng"; o.seguir = 1;
  doa_abrir(&o, NULL, 0);
  CONFERE(esperarPronto(), "follow session prepares");
  { DoaMapa mp;
    memset(&mp, 0, sizeof mp);
    mp.n = 2; mp.k = 1.0;
    mp.t[0].fim = 40; mp.t[0].desloc = -1.5; mp.t[1].ini = 40; mp.t[1].desloc = -0.5;
    doa_mapa_definir(&mp, 10.0);
    CONFERE(ultMapa.n == 3 && ultMapa.tr[1].origem == 1 && ultMapa.arqId == 2,
            "follow: 40-41 s from the file's own eng track (origem %d, id %d)", ultMapa.tr[1].origem, ultMapa.arqId); }
  doa_fechar();

  // ---- a donor that does not open: the file's own tracks go on ----
  memset(&o, 0, sizeof o);
  o.orig = caminho("arquivo.mkv"); o.cab = ""; o.doador = caminho("nada.mp4"); o.doador_cab = ""; o.doador_padrao = 1; o.audio = 1;
  nAbrir = 0; nEscolher = 0;
  doa_abrir(&o, NULL, 0);
  CONFERE(esperarPronto(), "session without its donor prepares");
  CONFERE(doa_estado(m, sizeof m) == -1 && m[0], "doa_estado -1: %s", m);
  CONFERE(doa_rendicoes(r, 16) == 2 && nAbrir == 0 && escA == 3 && escD == -1 && doa_audio() == 1,
          "only the file's tracks, no hooks.abrir, the asked file track selected (id %d)", escA);
  doa_fechar();

  // ---- a donor whose header has no usable stream (review 02/12/2026: it crashed prepFonte) ----
  memset(&o, 0, sizeof o);
  o.orig = caminho("arquivo.mkv"); o.cab = ""; o.doador = caminho("sem_faixas.mkv"); o.doador_cab = ""; o.doador_padrao = 1; o.audio = 1;
  nAbrir = 0;
  doa_abrir(&o, NULL, 0);
  CONFERE(esperarPronto() && doa_estado(m, sizeof m) == -1 && nAbrir == 0 && doa_audio() == 1,
          "a donor with no stream in its header: the file's tracks go on (%s)", m);
  doa_fechar();

  // ---- the player could not add the donor ----
  memset(&o, 0, sizeof o);
  o.orig = caminho("arquivo.mkv"); o.cab = ""; o.doador = caminho("doador.mkv"); o.doador_cab = ""; o.doador_padrao = 1;
  abrirOk = 0;
  doa_abrir(&o, NULL, 0);
  CONFERE(esperarPronto() && doa_estado(m, sizeof m) == -1 && doa_audio() == 0 && escD == -1 && escA >= 0,
          "the player refused the donor: back to the file's track (%s)", m);
  doa_fechar();

  printf("%s: %d failure(s)\n", falhas ? "FAILED" : "PASSED", falhas);
  return falhas ? 1 : 0;
}
