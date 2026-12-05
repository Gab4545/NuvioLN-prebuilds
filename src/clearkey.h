// CLEARKEY (CNC Verse JioTV+, 05/12). The add-on's DASH-to-HLS converter hands
// back HLS that is still encrypted (CENC); the keys travel in the source URL as
// `clearkey=KID:KEY,KID:KEY,...` (hex, 32:32; base64url also accepted). NuvioTV
// gives them to Media3. Here: the Live TV proxy (Samsung, LG) decrypts with
// FFmpeg (src/cenc_ts.c); Android reads them in NvPlayer.kt (ChaveClara.kt).
#ifndef NV_CLEARKEY_H
#define NV_CLEARKEY_H
#include <stddef.h>

#define CLEARKEY_MAX 8

typedef struct { unsigned char kid[16], key[16]; } ClearKeyPar;
typedef struct { int n; ClearKeyPar p[CLEARKEY_MAX]; } ClearKeys;

// Reads `clearkey=` from the URL's query. Returns how many pairs were read
// (0: none or none valid). Bad pairs are skipped.
int clearkey_da_url(const char *url, ClearKeys *ck);
// The key for `kid`, or NULL.
const unsigned char *clearkey_achar(const ClearKeys *ck, const unsigned char kid[16]);
// "3c788870,8dfc8dae": the first 8 hex digits of each KID (never a key), for logs.
void clearkey_kids(const ClearKeys *ck, char *dst, size_t n);
// 32 hex digits of 16 bytes (dst >= 33).
void clearkey_hex(const unsigned char b[16], char *dst);

#endif
