// Screen look-ahead for the subtitles: the EGL part (see telalead.h).
// Main thread only: the subtitle clock is read while drawing, and the swap
// follows on the same thread.
#include "telalead.h"

#ifdef NV_ANDROID
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#ifndef EGL_TIMESTAMPS_ANDROID
#define EGL_TIMESTAMPS_ANDROID            0x3430
#endif
#ifndef EGL_DISPLAY_PRESENT_TIME_ANDROID
#define EGL_DISPLAY_PRESENT_TIME_ANDROID  0x343A
#endif
#ifndef EGL_TIMESTAMP_PENDING_ANDROID
#define EGL_TIMESTAMP_PENDING_ANDROID     ((EGLint)-2)
#endif
typedef long long NvEglNs;    // EGLnsecsANDROID
typedef unsigned long long NvEglId;   // EGLuint64KHR
typedef EGLBoolean (*NvProxId)(EGLDisplay, EGLSurface, NvEglId *);
typedef EGLBoolean (*NvTempos)(EGLDisplay, EGLSurface, NvEglId, EGLint, const EGLint *, NvEglNs *);
typedef EGLBoolean (*NvTemTempo)(EGLDisplay, EGLSurface, EGLint);

static NvTelaLead tela;
static double ultLeitura = -1.0;
static EGLSurface superficie = EGL_NO_SURFACE;
static int estado;            // 0 = not tried on this surface, 1 = on, -1 = can't
static NvProxId proxId;
static NvTempos tempos;
static int avisou;

static double mono(void) {
  struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
  return (double)ts.tv_sec + ts.tv_nsec / 1e9;
}

void telalead_leitura(double agora) { ultLeitura = agora; }

// Once per surface (SDL recreates it after a lost surface): is the extension
// there, does the TV report "shown" times, and switch them on.
static int ligar(EGLDisplay d, EGLSurface s) {
  const char *ext = eglQueryString(d, EGL_EXTENSIONS);
  NvTemTempo tem;
  if (!ext || !strstr(ext, "EGL_ANDROID_get_frame_timestamps")) return -1;
  proxId = (NvProxId)eglGetProcAddress("eglGetNextFrameIdANDROID");
  tempos = (NvTempos)eglGetProcAddress("eglGetFrameTimestampsANDROID");
  tem = (NvTemTempo)eglGetProcAddress("eglGetFrameTimestampSupportedANDROID");
  if (!proxId || !tempos || !tem) return -1;
  if (!tem(d, s, EGL_DISPLAY_PRESENT_TIME_ANDROID)) return -1;
  if (!eglSurfaceAttrib(d, s, EGL_TIMESTAMPS_ANDROID, EGL_TRUE)) return -1;
  return 1;
}

void telalead_antes_troca(void) {
  EGLDisplay d = eglGetCurrentDisplay();
  EGLSurface s = eglGetCurrentSurface(EGL_DRAW);
  double agora = mono();
  int i;
  if (d == EGL_NO_DISPLAY || s == EGL_NO_SURFACE) return;
  if (s != superficie) { superficie = s; estado = 0; tela.nPend = 0; }
  if (!estado) {
    estado = ligar(d, s);
    if (!avisou || estado > 0) {
      printf("[ass] screen look-ahead: %s\n", estado > 0
             ? "this TV reports when each frame is shown; measuring"
             : "this TV does not report when frames are shown; subtitles read the clock at draw time");
      fflush(stdout);
      avisou = 1;
    }
  }
  if (estado < 0) return;
  // Frames already swapped: when were they shown?
  for (i = 0; i < tela.nPend; ) {
    static const EGLint qual[1] = { EGL_DISPLAY_PRESENT_TIME_ANDROID };
    NvEglNs v = 0;
    if (!tempos(d, s, (NvEglId)tela.id[i], 1, qual, &v)) { nv_telalead_tirar(&tela, i); continue; }   // too old
    if (v == EGL_TIMESTAMP_PENDING_ANDROID) { i++; continue; }
    if (v <= 0) { nv_telalead_tirar(&tela, i); continue; }   // never shown (dropped frame)
    nv_telalead_mostrado(&tela, i, v / 1e9);
  }
  // This frame: its id, and when it read the subtitle clock (this frame only).
  { NvEglId id;
    double lido = ultLeitura >= 0.0 && agora - ultLeitura < 0.1 ? ultLeitura : agora;
    if (proxId(d, s, &id)) nv_telalead_pendente(&tela, (uint64_t)id, lido); }
  ultLeitura = -1.0;
}

// SDL recreates the surface after the app was hidden, and EGL may hand back
// the same handle: check the new one again at the next swap.
void telalead_esquecer(void) { superficie = EGL_NO_SURFACE; }

double telalead_s(void) { return estado > 0 ? nv_telalead_valor(&tela) : 0.0; }
int telalead_estado(int *amostras) { if (amostras) *amostras = tela.n; return estado; }

#else
void   telalead_leitura(double agora) { (void)agora; }
void   telalead_antes_troca(void) {}
void   telalead_esquecer(void) {}
double telalead_s(void) { return 0.0; }
int    telalead_estado(int *amostras) { if (amostras) *amostras = 0; return -1; }
#endif
