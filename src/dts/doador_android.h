/* AUDIO FROM ANOTHER SOURCE on Android (the donor on Media3): the hooks the
 * C donor engine (doador_android.c) calls into the player backend
 * (video_android.c -> NvPlayer.kt). The rest of the API is doador_tpk.h.
 * Copy of handoffs/feat-android-audio-donor/CONTRACT.md section 1; the
 * engine's owner reconciles this file. */
#ifndef NV_DOADOR_ANDROID_H
#define NV_DOADOR_ANDROID_H

#define DOA_AND_TRECHOS 64
typedef struct { double ini, fim;   /* file time, s; fim<=0 = to the end */
                 double desloc;     /* file = k*donor + desloc inside the stretch */
                 int origem; } DoaAndTrecho;   /* 0 donor audio, 1 the file's own track (follow), 2 silence */
typedef struct { double k;          /* 1.0 same speed; PAL e.g. 25/23.976 (from ppm) */
                 int n; DoaAndTrecho tr[DOA_AND_TRECHOS];  /* n=0: one stretch over the whole film with desloc below */
                 double desloc;
                 int arqId;         /* container track id of the file track used for origem 1, -1 none */
               } DoaAndMapa;
typedef struct {
  int  (*abrir)(const char *url, const char *cab, int donorTrackId, double posS); /* build merged source; 0 = failed */
  void (*fechar)(double posS);                    /* drop the donor from the merge (frees its connection) */
  void (*mapa)(const DoaAndMapa *m, int seekInPlace);
  void (*escolher)(int donorTrackId, int fileTrackId); /* select one: donor track (container id) or file track (id); other = -1 */
} DoaAndHooks;
void doa_android_hooks(const DoaAndHooks *h);
/* Kotlin -> C (JNI, defined in doador_android.c):
 *  NvPlayer.nativeDoadorPacote(fonte:Int 0=file 1=donor, trackId:Int container id, ptsUs:Long, data:ByteArray, n:Int)
 *      compressed audio packet as demuxed (live tap for the fine match / per-stretch refine / follow).
 *  NvPlayer.nativeDoadorEvento(tipo:Int, a:Int, b:Long, texto:String)
 *      tipo 1 merged source prepared, 2 donor first sample (b = file-time us), 3 donor load error (texto = reason, no URL),
 *      4 health (a = kB/s of the donor loader, b = ms since its last byte), 5 donor audio renderer started (a = 1 PCM, 0 bitstream).
 *  NvPlayer.nativeDoadorQuer(): Boolean  -- 1 while a capture wants live packets (Kotlin drops the tap otherwise). */
#endif
