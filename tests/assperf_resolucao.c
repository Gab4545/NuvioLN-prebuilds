// Render resolution modes (src/assperf.c, owner 03/12/2026): Optimized (the
// old High auto) and Full. Optimized is 100 % in quiet scenes; while busy text
// 100 % and the blur at the clean value (no lines on strip gradients) nearest
// above 50 % up to 75 %, worked out from the frame height (layout x k, k = 2 on
// a 4K UI) and the script's PlayResY. Scripts of 540 lines or fewer: blur the
// highest clean value up to 100 %. Full: always 100 %, one pass, no split.
#include "assperf.h"
#include <math.h>
#include <stdio.h>

static int falhas;
#define OK(c, m) do { if (c) printf("ok   %s\n", m); else { printf("FAIL %s\n", m); falhas++; } } while (0)
#define PERTO(a, b) (fabs((a) - (b)) < 0.0005)

static int quadro(double *tx, double *bl) { return assperf_resolucao_quadro(tx, bl); }
static void modo(int v, double *tx, double *bl, int *d) {
  assperf_teste_definir(AP_ESCALA, v);
  *d = quadro(tx, bl);
}

int main(void) {
  double tx, bl; int d;
  assperf_grade_definir(1080, 1080);
  modo(AP_RES_ALTO, &tx, &bl, &d);
  OK(!d && tx == 1.0 && bl == 0.0, "Optimized, quiet scene: one pass at 100 %");
  OK(!assperf_reduzido() && assperf_escala_blur() == 0.0, "quiet: not reduced");
  assperf_previsao(400, 0, 50, 400, 0);   /* forecast: a busy scene */

  /* 1080 UI (k = 1), 1080p script: clean f = p. */
  modo(AP_RES_ALTO, &tx, &bl, &d);
  OK(d && tx == 1.0 && PERTO(bl, 0.50), "Optimized, busy, 1080 UI, 1080p: text 100, blur 50");
  OK(assperf_reduzido() && assperf_escala() == 1.0 && PERTO(assperf_escala_blur(), 0.50), "Optimized, busy: reduced (blur only)");
  modo(AP_RES_TOTAL, &tx, &bl, &d);
  OK(!d && tx == 1.0 && bl == 0.0, "Full, busy: one pass at 100 %, no split");
  OK(!assperf_reduzido() && assperf_escala() == 1.0 && assperf_escala_blur() == 0.0, "Full, busy: never reduced");

  /* 4K UI (k = 2): frame 2160 px. */
  assperf_grade_definir(2160, 1080);
  modo(AP_RES_ALTO, &tx, &bl, &d);
  OK(d && tx == 1.0 && PERTO(bl, 0.50), "Optimized, 4K UI, 1080p: blur 50");
  modo(AP_RES_TOTAL, &tx, &bl, &d);
  OK(!d && tx == 1.0 && bl == 0.0, "Full, 4K UI, 1080p: 100 %, no split");
  assperf_grade_definir(1080, 720);
  modo(AP_RES_ALTO, &tx, &bl, &d);
  OK(d && PERTO(bl, 2.0 / 3.0), "Optimized, 1080 UI, 720p: blur 66.7 (f 1)");

  /* 480p: blur the highest clean value up to 100. */
  assperf_grade_definir(1080, 480);
  modo(AP_RES_ALTO, &tx, &bl, &d);
  OK(d && tx == 1.0 && PERTO(bl, 480.0 * 2.0 / 1080.0), "Optimized, 1080 UI, 480p: text 100, blur 88.9 (f 2)");

  /* Saved files. */
  OK(assperf_teste_lido(AP_ESCALA, 0) == AP_RES_ALTO, "a saved fixed 100 % reads as Optimized");
  OK(assperf_teste_lido(AP_ESCALA, 2) == AP_RES_ALTO, "a saved fixed 75 % reads as Optimized");
  OK(assperf_teste_lido(AP_ESCALA, AP_RES_BAIXO) == AP_RES_ALTO && assperf_teste_lido(AP_ESCALA, AP_RES_MEDIO) == AP_RES_ALTO,
     "a saved Low or Medium auto (removed) reads as Optimized");
  OK(assperf_teste_lido(AP_ESCALA, AP_RES_CUSTOM_VELHO) == -1, "a saved Custom auto (6, removed) is refused: the default stays");
  OK(assperf_teste_lido(AP_ESCALA, AP_RES_ALTO) == AP_RES_ALTO && assperf_teste_lido(AP_ESCALA, AP_RES_TOTAL) == AP_RES_TOTAL,
     "Optimized and Full read back as saved");
  OK(assperf_teste_lido(AP_ESCALA, 1) == -1 && assperf_teste_lido(AP_ESCALA, 4) == -1 && assperf_teste_lido(AP_ESCALA, 9) == -1,
     "unknown modes refused (default kept)");
  /* Default, nothing saved: Optimized on every TV (owner 03/12/2026). */
  assperf_tizen_definir(9); OK(assperf_get(AP_ESCALA) == AP_RES_ALTO, "Tizen 9, nothing saved: Optimized");
  assperf_tizen_definir(6); OK(assperf_get(AP_ESCALA) == AP_RES_ALTO, "Tizen 6, nothing saved: Optimized");
  assperf_tizen_definir(4); OK(assperf_get(AP_ESCALA) == AP_RES_ALTO, "Tizen 4, nothing saved: Optimized");
  assperf_tizen_definir(0); OK(assperf_get(AP_ESCALA) == AP_RES_ALTO, "Tizen unknown: Optimized");
  printf(falhas ? "assperf_resolucao: %d FAIL\n" : "assperf_resolucao: ok\n", falhas);
  return falhas != 0;
}
