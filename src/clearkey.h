// CLEARKEY (CNC Verse JioTV+, 05/12). The add-on's DASH-to-HLS converter hands
// back HLS that is still encrypted (CENC); the keys travel in the source URL as
// `clearkey=KID:KEY,KID:KEY,...` (hex, 32:32; base64url also accepted). The
// add-on's next version sends them in behaviorHints.clearKeys instead, most
// likely beside a plain DASH .mpd (the proxy reads both, src/mpd.c). NuvioTV
// gives them to Media3. Here: the Live TV proxy (Samsung, LG) decrypts with
// FFmpeg (src/cenc_ts.c); Android reads them in NvPlayer.kt (ChaveClara.kt).
#ifndef NV_CLEARKEY_H
#define NV_CLEARKEY_H
#include <stddef.h>

#define CLEARKEY_MAX 8

typedef struct { unsigned char kid[16], key[16]; } ClearKeyPar;
typedef struct { int n, addon; ClearKeyPar p[CLEARKEY_MAX]; } ClearKeys;   // addon: from behaviorHints

// Reads `clearkey=` from the URL's query. Returns how many pairs were read
// (0: none or none valid). Bad pairs are skipped.
int clearkey_da_url(const char *url, ClearKeys *ck);
// "kid:key,kid:key" (`,` or `;`; each side hex, UUID or base64/base64url).
// Repeated KIDs are dropped. Returns how many pairs were read.
int clearkey_de_pares(const char *txt, ClearKeys *ck);
// The pairs back as lowercase hex "kid:key,..." (for the Android player). SECRET.
void clearkey_texto(const ClearKeys *ck, char *dst, size_t n);
// THE ADD-ON'S KEYS (behaviorHints.clearKeys, the field NuvioTV reads): the
// stream parser files them by source URL (memory only, URL hashed), and the
// proxy and the Android player look them up by the same URL. Logs only the
// KID prefixes, once per new entry. Returns how many pairs were filed.
int clearkey_registrar(const char *url, const char *pares);
int clearkey_do_registro(const char *url, ClearKeys *ck);
// The URL's clearkey= first, else the add-on's keys for that URL.
int clearkey_da_fonte(const char *url, ClearKeys *ck);
// The key for `kid`, or NULL.
const unsigned char *clearkey_achar(const ClearKeys *ck, const unsigned char kid[16]);
// "3c788870,8dfc8dae": the first 8 hex digits of each KID (never a key), for logs.
void clearkey_kids(const ClearKeys *ck, char *dst, size_t n);
// 32 hex digits of 16 bytes (dst >= 33).
void clearkey_hex(const unsigned char b[16], char *dst);

#endif
