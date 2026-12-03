// Android frame clock (src/quadrorel.h) driving the real subtitle clock
// (src/relogio.c), on the PC.
//
// The scene: 24 fps video whose picture is 80 ms behind the audio position
// (the TV's video path). Media3 says each frame's time and when it goes on
// screen, 40 ms before that moment (a future stamp). The position readings are
// the audio's, arriving 0-40 ms late.
#include <math.h>
#include <stdio.h>
#include "quadrorel.h"
#include "relogio.h"

static int falhas;
#define CHECA(c, m) do { if (!(c)) { printf("quadrorel: FAILED - %s\n", m); falhas++; } } while (0)

#define ATRASO_IMAGEM 0.080   // picture behind the audio
#define ANTECEDE      0.040   // frame time delivered this long before it shows

// Where the picture is at monotonic time t (video started at t = 100 s, pos 0).
static double imagem(double t) { return t - 100.0 - ATRASO_IMAGEM; }
static double audio(double t) { return t - 100.0; }

// Worst error over 3 s of playback read at 60 Hz, after 2 s of warm-up.
static double erro(int quadros) {
  Relogio r; double pior = 0.0, t;
  int k = 0, j = 0;
  relogio_zerar(&r);
  for (t = 100.5; t < 105.5; t += 1.0 / 60.0) {
    if (quadros) {
      // every frame whose delivery moment has come
      for (;;) {
        double mostra = 100.0 + ATRASO_IMAGEM + k / 24.0;   // frame k on screen
        if (mostra - ANTECEDE > t) break;
        relogio_amostra_carimbo(&r, k / 24.0, mostra, 0.002, 1);
        k++;
      }
    } else {
      // a position reading every 40 ms, taken at 100.5 + 0.04j, delivered 0-40 ms later
      for (;;) {
        double tirada = 100.5 + j * 0.040, chega = tirada + (j % 5) * 0.010;
        if (chega > t) break;
        relogio_amostra_carimbo(&r, audio(tirada), chega, 0.002, 1);
        j++;
      }
    }
    if (t >= 102.5) {
      double e = fabs(relogio_ler(&r, t) - imagem(t));
      if (e > pior) pior = e;
    }
  }
  return pior;
}

int main(void) {
  // Rules.
  CHECA(nv_quadro_aceita(600.0, 600.3), "near frame refused");
  CHECA(!nv_quadro_aceita(600.0, 1.0), "far frame accepted");
  CHECA(!nv_quadro_aceita(-0.04, 0.0), "negative frame time accepted");
  CHECA(!nv_quadro_aceita(NAN, 0.0), "NaN accepted");
  CHECA(!nv_quadro_fluindo(0.0, 5.0), "no frame yet counted as flowing");
  CHECA(nv_quadro_fluindo(5.0, 5.1), "recent frame not flowing");
  CHECA(!nv_quadro_fluindo(5.0, 5.0 + NV_QUADRO_RECENTE_S + 0.001), "stale frames still flowing (tunneling fallback never comes)");

  // The point of it: frame times put the subtitle on the picture.
  { double eq = erro(1), ep = erro(0);
    printf("quadrorel: worst error vs the picture: frame times %.1f ms, position readings %.1f ms\n",
           eq * 1000.0, ep * 1000.0);
    CHECA(eq < 0.005, "frame clock more than 5 ms off the picture");
    CHECA(ep > 0.050, "the scene does not show the position readings' error");
  }
  if (falhas) return 1;
  printf("quadrorel: ok\n");
  return 0;
}
