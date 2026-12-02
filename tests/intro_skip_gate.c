// The automatic intro skip must not fire on top of a seek the TV cannot take.
//
// Defect (log 23/11): "[player] tocando em 1646 ms" and 3 ms later the auto skip, "Failed to set play position : InvalidState", the player died, and the reconnect repeated the SAME seek three times. Two sources ended in "escolha manual nao abriu em 25001 ms: erro de fonte", and the app blamed the sources ("8 ja recusada(s) pelo automatico") when the problem was the seek.
//
// #21 fix-up: no position rule ("past 0.25 s" is true at once after a resume). On Tizen 4/5 a seek asked before the first frame is held by video_tpk.c until the clock moves (#18, tests/tpk40-busca-presa.sh). What this pins: a refused seek holds the next attempt for 2 s, one retry at most, and on 4/5 a seek in flight blocks the skip.
//
// The TIMING is pinned too: the skip is only useful if it lands inside the intro, so the wait is checked against the shortest intro measured in the log.
//
//   bash tests/intro_skip_gate.sh   (this file is built with NV_TPK40)
#include "../src/intro_skip_gate.h"
#include "../src/creditosauto.h"
#include <stdio.h>

static int failures;
static void ok(int cond, const char *label) {
  printf("  %-66s %s\n", label, cond ? "ok" : "false");
  if (!cond) failures++;
}

int main(void) {
  printf("intro skip (Tizen 4/5)\n");

  // No position rule: playing at 0.00 s may skip (the first-frame hold covers the seek).
  ok(nv_intro_skip_ready(0, -1) == 1, "idle, never refused: may skip (the #18 hold covers frame 0)");

  // A seek in flight: do not send another.
  ok(nv_intro_skip_ready(1, -1) == 0, "a seek in flight does not trigger another skip");

  // A recent refusal: wait, and do not repeat three times like the log.
  ok(nv_intro_skip_ready(0, 0) == 0, "refused now: does not skip");
  ok(nv_intro_skip_ready(0, 1000) == 0, "refused 1 s ago: still waits");
  ok(nv_intro_skip_ready(0, 2100) == 1, "refused 2.1 s ago: tries again");

  // The skip must land INSIDE the intro. Measured in the log, intros run 49-54 s
  // (one 264 s). Worst case: the first frame (1.646 s in the log), a refusal, the
  // hold, a retry.
  {
    const double shortestIntro = 49.0;
    double worst = 1.646 + INTRO_SKIP_HOLD_MS / 1000.0;
    printf("  worst case before the retry: %.2f s (shortest intro: %.0f s)\n", worst, shortestIntro);
    ok(worst < shortestIntro / 2.0, "the retry still lands in the first half of the shortest intro");
  }

  // Retry cap: a refused auto-skip may retry once, then stops so a broken file cannot loop forever.
  ok(nv_intro_skip_can_retry(1) == 1, "first refusal allows one retry");
  ok(nv_intro_skip_can_retry(INTRO_SKIP_MAX_ATTEMPTS) == 0, "reaching max attempts stops retrying");

  // Pending-seek interaction: creditosauto_buscar() arms buscaPendente for 8 s; clearing it on
  // refusal lets the retry fire right after the 2 s hold instead of waiting 8 + 2 = 10 s.
  {
    CreditosAuto ca;
    unsigned t, retryAt = 0;
    int skipPending = 1, skipRefusalSeen = 0, skipAttempts = 1;
    unsigned skipRefusalAt = 0;
    creditosauto_zerar(&ca);
    creditosauto_buscar(&ca, 90.25);
    for (t = 1050; t <= 12000; t += 16) {
      // Refusal observed before `!ca.buscaPendente` runs (mirrors observeSkipRefusal in player.c).
      if (t == 1050 && skipPending) {
        skipRefusalAt = t; skipRefusalSeen = 1; skipPending = 0;
        ca.buscaPendente = 0;
      }
      if (!ca.buscaPendente &&
          nv_intro_skip_ready(0, skipRefusalSeen ? (long)(t - skipRefusalAt) : -1) &&
          nv_intro_skip_can_retry(skipAttempts)) {
        retryAt = t;
        break;
      }
      creditosauto_aguardar(&ca, 1.0, 1, 0, t);
    }
    ok(retryAt > 0 && retryAt - 1050u <= INTRO_SKIP_HOLD_MS + 32u,
       "refused seek clears pending guard and retries right after 2 s hold");
  }

  // And the case that must keep working: a resume in the middle, no seek in flight.
  ok(nv_intro_skip_ready(0, -1) == 1, "a mid-episode resume skips normally");

  if (failures) { printf("intro_skip_gate: %d false\n", failures); return 1; }
  printf("intro_skip_gate: ok\n");
  return 0;
}
