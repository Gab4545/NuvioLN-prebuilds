/* AUDIO FROM ANOTHER SOURCE on the Android .apk (donor, owner 01/12/2026).
 *
 * The whole doador_tpk.h API with Tizen's semantics (src/dts/doador_android.c
 * is a diff of doador_tpk.c). Media3 plays one merged source: the file (video,
 * its own audio, subtitles) MERGED WITH the donor (its audio tracks only).
 * C keeps every decision (track choice, subtitle and audio match, edit map,
 * follow, speed, health); Kotlin executes them through the hooks below.
 *
 * Compared with the Samsung engine there is no local HTTP server, no master
 * playlist, no audio segments and no AC3/FLAC conversion: where Tizen wrote a
 * donor packet at "its time * k + offset" into a segment, Android hands Media3
 * the same line (DoaAndMapa) and Media3's donor period maps its samples.
 * Where Tizen tapped the packets it served (the converter's reads of the file,
 * the generator's reads of the donor), Kotlin hands the demuxed audio packets
 * of both sources to nativeDoadorPacote while a capture wants them.
 *
 * Both files' headers (track list, seek index, subtitle Cues) are read here
 * with the thumbnails' mini-FFmpeg over ranged reads (rede_baixar_trecho64_final,
 * as a side read: on debrid hosts it shares the C side's one connection).
 * Nothing here logs a URL.
 *
 * Compiled only with NV_ANDROID && NV_MINI_FFMPEG (every APK); without
 * libswresample in that FFmpeg (an old cache, NV_MINI_SWR unset) the calls are
 * stubs and doa_disponivel() == 0. Host test: tests/doador_android.sh. */
#ifndef NV_DOADOR_ANDROID_H
#define NV_DOADOR_ANDROID_H
#include <stdint.h>
#include "doador_tpk.h"

#define DOA_AND_TRECHOS 64
typedef struct { double ini, fim;   /* file time, s; fim<=0 = to the end (the first stretch's ini is 0 and covers anything before) */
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
/* The hooks always run on the thread that calls the doa_* API (the app's main
 * loop), never on the engine's threads: what those decide (the session ready,
 * a follow shift, a stretch's refine) waits for the next doa_* call or for
 * doa_android_bombear(). doa_desloc, doa_definir_audio and doa_mapa_definir
 * run theirs inside the call (synchronously). NULL clears them.
 * doa_pedidos_audio() counts the donor's audio the player read: its packets
 * seen by nativeDoadorPacote, the first sample and renderer events, health
 * reports with bytes coming (Tizen: its audio segment requests). */
void doa_android_hooks(const DoaAndHooks *h);
/* Kotlin -> C (JNI, defined in doador_android.c):
 *  NvPlayer.nativeDoadorPacote(fonte:Int 0=file 1=donor, trackId:Int container id, ptsUs:Long, data:ByteArray, n:Int)
 *      compressed audio packet as demuxed (live tap for the fine match / per-stretch refine / follow).
 *  NvPlayer.nativeDoadorEvento(tipo:Int, a:Int, b:Long, texto:String)
 *      tipo 1 merged source prepared, 2 donor first sample (b = file-time us), 3 donor load error (texto = reason, no URL),
 *      4 health (a = kB/s of the donor loader, b = ms since its last byte), 5 donor audio renderer started (a = 1 PCM, 0 bitstream).
 *  NvPlayer.nativeDoadorQuer(): Boolean  -- 1 while a capture wants live packets (Kotlin drops the tap otherwise). */

/* ---- Android additions (beyond doador_tpk.h) ---- */
/* Runs the hooks the engine's threads left pending. Call it from the main
 * loop (every frame or tick) while doa_ativo(). Every other doa_* call made
 * from the main loop does the same on its way. */
void doa_android_bombear(void);
/* doa_desloc with the seek decided by the caller: seekInPlace 1 = the player
 * seeks in place (Tizen's "the app then seeks in place"), 0 = the next
 * samples carry it (an audio refine's result), -1 = as doa_desloc decides
 * (0 for the ms of the last audio refine handed out, 1 otherwise). The seek is
 * internal: never a user seek. */
void doa_android_desloc(int ms, int seekInPlace);
/* The JNI calls' bodies, for the host test (same arguments, data copied by the caller). */
void doa_android_pacote(int fonte, int trackId, int64_t ptsUs, const uint8_t *data, int n);
void doa_android_evento(int tipo, int a, int64_t b, const char *texto);
int  doa_android_quer(void);
#endif
