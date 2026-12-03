// When the automatic intro skip may fire.
//
// `tocando` arrives when the host accepted Start, not when the demuxer can seek. Measured (log 23/11): "[player] tocando em 1646 ms", the auto skip 3 ms later, "Failed to set play position : InvalidState", the player died, and the reconnect repeated the same seek three times. Two sources ended in "escolha manual nao abriu em 25001 ms: erro de fonte" and the sheet blamed them ("8 ja recusada(s) pelo automatico") when the defect was the seek.
//
// No position rule here (#21 fix-up): "position past 0.25 s" is true at once after a resume, and on Tizen 4/5 a seek asked before the first frame is already held by video_tpk.c until the clock moves (#18, src/firstframe.h). What stays: a recently refused seek holds the next attempt, and on 4/5 a seek in flight does too. `refusalAgeMs` is how long ago the last refusal of THIS playback was seen, -1 = never.
//
// The hold is short on purpose, not a number picked by feel. The intros on this show are 49-54 s (one was 264 s) and the skip exists to land in the first seconds of that, so a 30 s hold ate the whole intro and turned the skip into "never skips". Two seconds cover the case in the log, where the seek is refused, the player reopens, and the position moves again about 2 s later. The hold is not what prevents the three repeats either: not resending a seek on top of a refusal is, and 2 s already separates attempts.
#define INTRO_SKIP_HOLD_MS    2000u
#define INTRO_SKIP_MAX_ATTEMPTS  2

// The refusal hold and the one retry: every Tizen, and LG since 03/12/2026 (a seek video.c gave up on after its own NV_SEEK_MAX retries) (before, a refused auto-skip is marked done and never retried on any TV). The seek-in-flight rule: Tizen 4/5 only (`NV_TPK40`), where it was measured. `static inline`, so it folds to a few compares.
// seekInFlight: unconfirmed seek; refusalAgeMs: -1 = never.
static inline int nv_intro_skip_ready(int seekInFlight, long refusalAgeMs) {
  if (refusalAgeMs >= 0 && (unsigned long)refusalAgeMs < INTRO_SKIP_HOLD_MS) return 0;
#ifdef NV_TPK40
  if (seekInFlight) return 0;
#else
  (void)seekInFlight;
#endif
  return 1;
}
static inline int nv_intro_skip_can_retry(int attempts) {
  return attempts < INTRO_SKIP_MAX_ATTEMPTS;
}
