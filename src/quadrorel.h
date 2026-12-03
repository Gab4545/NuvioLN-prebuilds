// FRAME CLOCK FOR THE SUBTITLES (Android, 03/12/2026, the way NuvioTV does it).
//
// Before: the subtitle clock read the player's position every 40 ms. That
// number is the AUDIO's position, not the picture's: the picture goes through
// the TV's video path and can be a frame or more behind or ahead of it, and
// each reading lands up to 40 ms after it was taken.
//
// Now: for every video frame Media3 says which frame it is (its time in the
// video) and the exact moment it will be on screen (System.nanoTime, the same
// monotonic clock the C side uses). That pair goes straight into the subtitle
// clock (relogio_amostra_carimbo): the subtitle is placed by the picture that
// is really showing, not by the audio's position.
//
// Fallback: with tunneling (and on some TVs) no frame times arrive. Then the
// position readings feed the clock as before. Position readings are held back
// only while frame times keep coming (NV_QUADRO_RECENTE_S), so the clock never
// mixes the two.
//
// Safety: a frame time more than NV_QUADRO_LONGE_S from the app's position is
// not used (a stream whose frame times are counted from somewhere else would
// put every subtitle in the wrong place); the log says so once per video.
//
// Style > "Sincronia por quadro" (Frame sync) turns it off for the TV test.
// Pure, no SDL, so tests/quadrorel.sh drives it on the PC.
#ifndef NV_QUADROREL_H
#define NV_QUADROREL_H
#include <math.h>

#define NV_QUADRO_RECENTE_S  0.30
#define NV_QUADRO_LONGE_S    2.0

// 1 = this frame time may feed the subtitle clock.
static inline int nv_quadro_aceita(double ptsS, double posAppS) {
  return isfinite(ptsS) && ptsS >= 0.0 && fabs(ptsS - posAppS) <= NV_QUADRO_LONGE_S;
}

// 1 = frame times are flowing (the last one arrived less than
// NV_QUADRO_RECENTE_S ago): position readings stay out of the clock.
// ultQuadro = monotonic s of the last accepted frame, 0 = none yet.
static inline int nv_quadro_fluindo(double ultQuadro, double agora) {
  return ultQuadro > 0.0 && agora - ultQuadro >= 0.0 && agora - ultQuadro < NV_QUADRO_RECENTE_S;
}

#endif
