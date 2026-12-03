// The intro-skip gate on Tizen 6+ (src/intro_skip_gate.h, built without NV_TPK40).
// #21 fix-up: the refusal hold and the one retry apply on every Tizen (today a
// refused auto-skip is marked done and never retried on any TV). The
// seek-in-flight rule stays 4/5 only, where it was measured: on 6+ a seek in
// flight alone must not hold the skip.
//
//   bash tests/intro_skip_gate.sh   (builds this without NV_TPK40)
#include "../src/intro_skip_gate.h"
#include <stdio.h>

int main(void) {
  struct { int seekInFlight; long refusalAgeMs; int want; const char *label; } cases[] = {
    { 1, -1,   1, "seek in flight, never refused: skips (4/5 rule only)" },
    { 0, -1,   1, "idle, never refused: skips as before" },
    { 0, 500,  0, "refused 0.5 s ago: waits for the hold" },
    { 0, 2100, 1, "refused 2.1 s ago: retries" },
  };
  int i, failures = 0;
  int n = (int)(sizeof cases / sizeof cases[0]);
  for (i = 0; i < n; i++) {
    int r = nv_intro_skip_ready(cases[i].seekInFlight, cases[i].refusalAgeMs);
    printf("  %-52s -> %d %s\n", cases[i].label, r, r == cases[i].want ? "ok" : "FALSE");
    if (r != cases[i].want) failures++;
  }
  if (nv_intro_skip_can_retry(1) != 1 || nv_intro_skip_can_retry(INTRO_SKIP_MAX_ATTEMPTS) != 0) {
    printf("  one retry on 6+ too                                    -> FALSE\n"); failures++;
  } else printf("  one retry on 6+ too                                    -> ok\n");
  if (failures) { printf("intro_skip_gate_6plus: %d false\n", failures); return 1; }
  printf("intro_skip_gate_6plus: ok\n");
  return 0;
}
