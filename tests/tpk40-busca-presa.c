// TIZEN 4/5: A SEEK BEFORE THE FIRST FRAME IS HELD (#18, KeijoMika + fix-up).
//
// The 4/5 demuxer refuses or drops a seek sent before a frame is decoded, so
// video_tpk.c holds it and sends it on the tick the clock first moves. The
// fix-up adds two exits: the held seek goes anyway 8 s after playback began
// (a stall at the start must not swallow every seek), and the app's own
// resume seek (video_tpk_buscar_retomada) is never held.
#include <stdio.h>
#include <string.h>
#include "video.h"
#include <SDL2/SDL.h>
#include <stdlib.h>
#include <unistd.h>
#include "nvtmp.h"

// These fixtures never resolve a TorBox file link. Fail closed if requested.
int debrid_tb_link(int usenet, int item, int file, char *dst, unsigned n) {
  (void)usenet; (void)item; (void)file;
  if (n) dst[0] = 0;
  return 0;
}
const char *i18n(const char *s) { return s; }
const char *ling_nome(const char *c) { return c; }
int ling_casa(const char *c, const char *p) { (void)c; (void)p; return 0; }
const char *ling_audio(void) { return ""; }
const char *ling_audio2(void) { return ""; }
const char *ling_original(void) { return ""; }
int ling_tipo_legenda(const char *s, int f, int d) { (void)s; (void)f; (void)d; return 0; }
const char *ling_tipo_legenda_rotulo(int t) { (void)t; return ""; }


// Stubs for the dependencies #206 added to video_tpk.c (MKV header probe);
// not the subject of this test.
const char *ling_do_nome(const char *nome) { (void)nome; return NULL; }
int ling_letreiro(const char *nome, int forcado) { (void)nome; (void)forcado; return 0; }
void mkvass_aceitar_texto(int sim) { (void)sim; }
void mkvass_aceitar_imagem(int sim) { (void)sim; }

void nv_tpk_video_registrar(void (*)(const char *, const char *), void (*)(void), void (*)(int),
                            void (*)(int), void (*)(int), void (*)(int, int, int, int), int (*)(void));
void nv_tpk_video_registrar_faixas(void (*)(int, int));
void nv_tpk_video_faixa(int tipo, int idx, const char *lingua);
void nv_tpk_video_faixas_fim(int selAudio, int selLeg);
void video_bombear(void);
void nv_tpk_video_evento(int tipo, int a, int b);

// The 4/5 build reaches the DTS engine's counters; no DTS here.
#include "dts/dts_engine.h"
void dts_engine_rings(DtsEngineRings *out, int reset_peak) { (void)reset_peak; memset(out, 0, sizeof *out); }
int dts_remux_available(void) { return 0; }
size_t dts_remux_queued_bytes(void) { return 0; }
int dts_remux_queue_budget_mib(void) { return 0; }

static void hAbrir(const char *u, const char *c) { (void)u; (void)c; }
static void hSem(void) {}
static void hInt(int v) { (void)v; }
static void hJanela(int x, int y, int w, int h) { (void)x; (void)y; (void)w; (void)h; }
static int fakePosMs;
static int hPos(void) { return fakePosMs; }
static int nBuscas, ultBusca;
static void hBuscar(int ms) { nBuscas++; ultBusca = ms; }
static void hEscolher(int tipo, int idx) { (void)tipo; (void)idx; }

static int falhas;
static void ok(const char *nome, int cond) {
  printf("%s %s\n", cond ? "ok  " : "FALHA", nome);
  if (!cond) falhas++;
}
static void abrir(const char *url, int posMs) {
  fakePosMs = posMs;
  video_tocar(url);
  nv_tpk_video_evento(1, 100000, 0);   // ready
  nv_tpk_video_faixa(0, 0, "en"); nv_tpk_video_faixas_fim(0, -1);
}

int main(void) {
  nv_tpk_video_registrar(hAbrir, hSem, hInt, hBuscar, hInt, hJanela, hPos);
  nv_tpk_video_registrar_faixas(hEscolher);

  // 1. Held, then sent on the tick the clock moves.
  abrir("http://x/a.mkv", 0);
  nv_tpk_video_evento(2, 0, 0); video_bombear();
  video_buscar(600.0);
  ok("a seek before the first frame is held", nBuscas == 0);
  ok("the bar keeps the target while held", video_busca_em_voo());
  video_bombear();
  ok("still held while the clock stands", nBuscas == 0);
  fakePosMs = 300; video_bombear();
  ok("sent on the first frame", nBuscas == 1 && ultBusca == 600000);
  video_buscar(700.0);
  ok("after the first frame a seek goes at once", nBuscas == 2 && ultBusca == 700000);

  // 2. Held, and the clock never moves: sent 8 s after playback began.
  abrir("http://x/b.mkv", 0);
  nBuscas = 0;
  nv_tpk_video_evento(2, 0, 0); video_bombear();
  video_buscar(1200.0);
  { int t; for (t = 0; t < 7000; t += 100) { video_bombear(); SDL_Delay(100); } }
  ok("a stall still holds it at 7 s", nBuscas == 0);
  { int t; for (t = 0; t < 1500 && !nBuscas; t += 100) { video_bombear(); SDL_Delay(100); } }
  ok("a stall sends it by ~8 s", nBuscas == 1 && ultBusca == 1200000);

  // 3. The app's own resume seek is never held.
  abrir("http://x/c.mkv", 0);
  nBuscas = 0;
  nv_tpk_video_evento(2, 0, 0); video_bombear();
  video_tpk_buscar_retomada(2730.0);
  ok("the resume seek goes at once", nBuscas == 1 && ultBusca == 2730000);

  // 4. A new session forgets a held seek.
  abrir("http://x/d.mkv", 0);
  nBuscas = 0;
  video_buscar(50.0);
  abrir("http://x/e.mkv", 0);
  nv_tpk_video_evento(2, 0, 0); video_bombear();
  fakePosMs = 300; video_bombear();
  ok("a held seek does not leak into the next title", nBuscas == 0);

  if (falhas) { printf("tpk40-busca-presa: %d falha(s)\n", falhas); return 1; }
  printf("tpk40-busca-presa: ok\n");
  return 0;
}
