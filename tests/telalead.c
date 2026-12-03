// Screen look-ahead rules (src/telalead.h) with the real subtitle clock
// (src/relogio.c), on the PC.
#include <math.h>
#include <stdio.h>
#include "telalead.h"
#include "relogio.h"

static int falhas;
#define CHECA(c, m) do { if (!(c)) { printf("telalead: FAILED - %s\n", m); falhas++; } } while (0)

int main(void) {
  NvTelaLead s = {0};
  int k;
  // Nothing measured yet: no look-ahead.
  CHECA(nv_telalead_valor(&s) == 0.0, "look-ahead before any measurement");
  // Frames read the clock at 60 Hz and show 33 ms later (two vsyncs).
  for (k = 0; k < 20; k++) {
    nv_telalead_pendente(&s, (uint64_t)k, 10.0 + k / 60.0);
    nv_telalead_mostrado(&s, 0, 10.0 + k / 60.0 + 0.0333);
  }
  CHECA(fabs(nv_telalead_valor(&s) - 0.0333) < 0.0005, "median of a steady 33 ms");
  CHECA(s.nPend == 0, "answered frames left pending");
  // A stall (one frame shown 400 ms late) and garbage do not move it.
  nv_telalead_pendente(&s, 100, 20.0); nv_telalead_mostrado(&s, 0, 20.4);
  nv_telalead_pendente(&s, 101, 20.0); CHECA(!nv_telalead_mostrado(&s, 0, 19.0), "shown before read kept");
  nv_telalead_pendente(&s, 102, 20.0); CHECA(!nv_telalead_mostrado(&s, 0, 23.0), "3 s delay kept");
  CHECA(fabs(nv_telalead_valor(&s) - 0.0333) < 0.0005, "one stall moved the median");
  // Never more than NV_TELA_MAX_S.
  { NvTelaLead g = {0};
    for (k = 0; k < 10; k++) { nv_telalead_pendente(&g, (uint64_t)k, 1.0); nv_telalead_mostrado(&g, 0, 1.3); }
    CHECA(nv_telalead_valor(&g) == NV_TELA_MAX_S, "look-ahead above the ceiling"); }
  // Pending list full: the oldest goes, the newest stays.
  { NvTelaLead p = {0};
    for (k = 0; k < NV_TELA_PEND + 3; k++) nv_telalead_pendente(&p, (uint64_t)k, k);
    CHECA(p.nPend == NV_TELA_PEND && p.id[0] == 3 && p.id[NV_TELA_PEND - 1] == NV_TELA_PEND + 2, "pending list overflow"); }

  // With the clock: frames stamped with their on-screen moment; we draw at t
  // and our frame shows at t + 33 ms. Reading at t + look-ahead puts the
  // subtitle on the picture that is on screen when it shows.
  { Relogio r, r1; double t, pior0 = 0, pior1 = 0; int q = 0;   // one clock each: reading moves it
    relogio_zerar(&r); relogio_zerar(&r1);
    for (t = 100.0; t < 104.0; t += 1.0 / 60.0) {
      for (;;) {   // 24 fps, each frame time known 40 ms before it shows
        double mostra = 100.0 + q / 24.0;
        if (mostra - 0.040 > t) break;
        relogio_amostra_carimbo(&r, q / 24.0, mostra, 0.002, 1);
        relogio_amostra_carimbo(&r1, q / 24.0, mostra, 0.002, 1);
        q++;
      }
      if (t > 101.0) {
        double naTela = t + 0.0333 - 100.0;   // picture when our frame shows
        double e0 = fabs(relogio_ler(&r, t) - naTela);
        double e1 = fabs(relogio_ler(&r1, t + nv_telalead_valor(&s)) - naTela);
        if (e0 > pior0) pior0 = e0;
        if (e1 > pior1) pior1 = e1;
      }
    }
    printf("telalead: subtitle vs picture when shown: without look-ahead %.1f ms, with %.1f ms\n",
           pior0 * 1000.0, pior1 * 1000.0);
    CHECA(pior1 < 0.002, "look-ahead does not land on the picture");
    CHECA(pior0 > 0.030, "scene does not show the delay");
  }
  if (falhas) return 1;
  printf("telalead: ok\n");
  return 0;
}
