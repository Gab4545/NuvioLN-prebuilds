// READINGS FROM THE OLD PLACE RIGHT AFTER A SEEK (Android, ported 03/12/2026
// from the Samsung landing hold, de9e08666 / 5c17b815b).
//
// video_buscar puts the target in the position at once, but the seek itself is
// posted to the player's main thread (NvPlayer.buscar). A position tick already
// queued there runs first and reads the OLD place, and that reading overwrote
// the target: the bar slid back for a moment and the subtitle clock got one
// sample from the old place (old-place subtitles for a tick or more). Once
// seekTo runs, Media3 reports the target, so the gap is only the queue.
//
// Rule: after a seek of at least NV_SEEKVELHO_MIN_S, a reading still at the old
// place (from 0.5 s before it to NV_SEEKVELHO_PERTO_S after it: playback went on
// at 1x) is dropped, for at most NV_SEEKVELHO_PRAZO_MS. The first reading
// anywhere else ends the rule. Short seeks are left alone: there the old place
// and the landing can't be told apart, and a few hundred ms don't show.
//
// Pure, no SDL, so tests/seekvelho.sh drives it on the PC.
#ifndef NV_SEEKVELHO_H
#define NV_SEEKVELHO_H
#include <stdint.h>
#include <math.h>

#define NV_SEEKVELHO_MIN_S     5.0
#define NV_SEEKVELHO_PERTO_S   1.5
#define NV_SEEKVELHO_PRAZO_MS  1500u

typedef struct {
  int      ativo;
  double   de, para;      // old place, target (s)
  uint32_t desde;         // ms clock when the seek was asked
  unsigned descartadas;   // readings dropped for this seek
} NvSeekVelho;

static inline void nv_seekvelho_armar(NvSeekVelho *s, double de, double para, uint32_t agora) {
  s->ativo = isfinite(de) && isfinite(para) && de >= 0.0 && fabs(para - de) >= NV_SEEKVELHO_MIN_S;
  s->de = de; s->para = para; s->desde = agora; s->descartadas = 0;
}

// 1 = drop this reading (it is from the old place). When the rule ends,
// *fim = 1 once, so the caller can log how many were dropped.
static inline int nv_seekvelho_descartar(NvSeekVelho *s, double pos, uint32_t agora, int *fim) {
  if (fim) *fim = 0;
  if (!s->ativo) return 0;
  if ((uint32_t)(agora - s->desde) < NV_SEEKVELHO_PRAZO_MS &&
      pos >= s->de - 0.5 && pos <= s->de + NV_SEEKVELHO_PERTO_S) {
    s->descartadas++;
    return 1;
  }
  s->ativo = 0;
  if (fim) *fim = 1;
  return 0;
}

#endif
