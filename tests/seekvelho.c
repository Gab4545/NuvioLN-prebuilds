// Android: a position tick queued before the seek still reads the old place
// (src/seekvelho.h). The rule under test is the production header.
#include <stdio.h>
#include "seekvelho.h"
static int falhas;
#define CHECA(c, m) do { if (!(c)) { printf("seekvelho: FAILED - %s\n", m); falhas++; } } while (0)
int main(void) {
  NvSeekVelho s; int fim;
  // Seek 100 -> 600: an old-place tick is dropped, the target ends the rule once.
  nv_seekvelho_armar(&s, 100.0, 600.0, 1000);
  CHECA(nv_seekvelho_descartar(&s, 100.04, 1010, &fim) && !fim, "old-place tick kept");
  CHECA(nv_seekvelho_descartar(&s, 101.2, 1300, &fim), "old place after 0.3 s kept");
  CHECA(!nv_seekvelho_descartar(&s, 600.0, 1340, &fim) && fim, "target dropped or no end mark");
  CHECA(s.descartadas == 2, "dropped count");
  CHECA(!nv_seekvelho_descartar(&s, 100.1, 1400, &fim) && !fim, "rule did not end at the first new reading");
  // Landing on a keyframe a few seconds before the target is a new reading too.
  nv_seekvelho_armar(&s, 100.0, 600.0, 0);
  CHECA(!nv_seekvelho_descartar(&s, 596.3, 50, &fim), "keyframe landing dropped");
  // Backward seek: the old place is still recognised.
  nv_seekvelho_armar(&s, 900.0, 300.0, 0);
  CHECA(nv_seekvelho_descartar(&s, 900.3, 40, &fim), "backward: old place kept");
  CHECA(!nv_seekvelho_descartar(&s, 300.0, 80, &fim), "backward: target dropped");
  // Never longer than the deadline: a seek that never ran gives the position back.
  nv_seekvelho_armar(&s, 100.0, 600.0, 0);
  CHECA(!nv_seekvelho_descartar(&s, 101.0, NV_SEEKVELHO_PRAZO_MS, &fim) && fim, "deadline ignored");
  // Short seek (< 5 s): nothing dropped.
  nv_seekvelho_armar(&s, 100.0, 103.0, 0);
  CHECA(!nv_seekvelho_descartar(&s, 100.1, 10, &fim), "short seek filtered");
  // Clock wrap (uint32 ms).
  nv_seekvelho_armar(&s, 100.0, 600.0, 0xFFFFFF00u);
  CHECA(nv_seekvelho_descartar(&s, 100.1, 0x00000010u, &fim), "wrap broke the window");
  if (!falhas) printf("seekvelho: ok\n");
  return falhas != 0;
}
