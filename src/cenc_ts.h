// CENC fMP4 -> MPEG-TS for the Live TV proxy (CNC Verse JioTV+ ClearKey, 05/12).
//
// The add-on's converter serves HLS with fMP4 segments still encrypted (CENC,
// keys in the URL, clearkey.h). Samsung and LG players can't take ClearKey,
// and Tizen 4-5.5 refuse fMP4 HLS (PR 29), so the proxy (proxyts.c) feeds each
// segment, with its init segment, to FFmpeg's mov demuxer with
// `decryption_key` (cenc, cens, cbc1 and cbcs) and muxes video and audio into
// one continuous MPEG-TS. Needs the FFmpeg the .tpk and the LG build already
// link (mov demuxer, mpegts muxer, h264/hevc mp4toannexb); without it
// cencts_disponivel() is 0 and the proxy logs that and gives up.
//
// The FFmpeg switch lives only in cenc_ts.c: tools/tpk.sh refuses it in any header.
#ifndef NV_CENC_TS_H
#define NV_CENC_TS_H
#include <stddef.h>
#include "clearkey.h"

typedef struct CencTs CencTs;
// TS bytes out. 1 = keep going, 0 = stop (the reader went away).
typedef int (*CencTsSaida)(void *u, const unsigned char *b, size_t n);

int cencts_disponivel(void);
// The default KID of the first `tenc` box in an init segment. 1 if found.
int cencts_kid(const unsigned char *init, size_t n, unsigned char kid[16]);
// Track 0 is the video rendition (may also carry audio); track 1 the separate
// audio rendition (initA NULL when there is none). NULL on failure, with the
// reason in `motivo`.
CencTs *cencts_abrir(const unsigned char *initV, size_t nV, const unsigned char *initA, size_t nA,
                     const ClearKeys *ck, CencTsSaida saida, void *u, char *motivo, size_t nm);
// A new init segment for a track (EXT-X-MAP changed). Same codecs assumed.
int cencts_trocar_init(CencTs *c, int trilha, const unsigned char *init, size_t n);
// One media segment of a track. Returns the packets muxed (>= 0) or < 0 on a
// fatal error (motivo in cencts_erro).
int cencts_segmento(CencTs *c, int trilha, const unsigned char *seg, size_t n);
// "video h264 1280x720 kid=3c788870 chave=ok | audio aac 48000 Hz kid=..."
void cencts_descrever(const CencTs *c, char *dst, size_t n);
const char *cencts_erro(const CencTs *c);
// Packets dropped so far: still encrypted (no key for their KID) and out of order.
long cencts_cifrados(const CencTs *c);
long cencts_fora_de_ordem(const CencTs *c);
void cencts_fechar(CencTs *c);

#endif
