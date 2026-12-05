// CLEARKEY: keys from the source URL. See clearkey.h.
#include "clearkey.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

static int ckHex(int c) {
  return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 :
         c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

static int ckB64(int c) {
  return c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 :
         c >= '0' && c <= '9' ? c - '0' + 52 : c == '-' || c == '+' ? 62 : c == '_' || c == '/' ? 63 : -1;
}

// 16 bytes from 32 hex digits (dashes of a UUID ignored) or base64url
// (22 chars, padding optional). 1 when it read exactly 16 bytes.
static int ckLer16(const char *s, size_t k, unsigned char d[16]) {
  char limpo[64];
  size_t n = 0, i;
  int hex = 1;
  // A '-' is a UUID dash in hex but a digit in base64url: dropped only here.
  for (i = 0; i < k && n < sizeof limpo - 1; i++) if (s[i] != '-') limpo[n++] = s[i];
  if (n == 32) {
    for (i = 0; i < 32 && hex; i++) if (ckHex(limpo[i]) < 0) hex = 0;
    if (hex) {
      for (i = 0; i < 16; i++) d[i] = (unsigned char)(ckHex(limpo[2 * i]) << 4 | ckHex(limpo[2 * i + 1]));
      return 1;
    }
  }
  {
    unsigned acc = 0;
    int bits = 0;
    size_t o = 0;
    while (k && s[k - 1] == '=') k--;
    if (k != 22) return 0;
    for (i = 0; i < k; i++) {
      int v = ckB64(s[i]);
      if (v < 0) return 0;
      acc = acc << 6 | (unsigned)v; bits += 6;
      if (bits >= 8) { bits -= 8; if (o < 16) d[o++] = (unsigned char)(acc >> bits); }
    }
    return o == 16;
  }
}

int clearkey_da_url(const char *url, ClearKeys *ck) {
  const char *q, *p;
  char v[1024];
  size_t n = 0;
  memset(ck, 0, sizeof *ck);
  if (!url || !(q = strchr(url, '?'))) return 0;
  for (p = q; (p = strstr(p, "clearkey=")) != NULL; p += 9)
    if (p[-1] == '?' || p[-1] == '&') break;
  if (!p) return 0;
  p += 9;
  // Value up to '&' or '#', percent-decoded (%3A ':' and %2C ',' at least).
  while (*p && *p != '&' && *p != '#' && n < sizeof v - 1) {
    if (*p == '%' && ckHex(p[1]) >= 0 && ckHex(p[2]) >= 0) {
      v[n++] = (char)(ckHex(p[1]) << 4 | ckHex(p[2]));
      p += 3;
    } else v[n++] = *p++;
  }
  v[n] = 0;
  for (p = v; *p && ck->n < CLEARKEY_MAX;) {
    const char *fim = p + strcspn(p, ","), *d = memchr(p, ':', (size_t)(fim - p));
    ClearKeyPar par;
    while (*p == ' ') p++;
    if (d && ckLer16(p, (size_t)(d - p), par.kid) && ckLer16(d + 1, (size_t)(fim - d - 1), par.key))
      ck->p[ck->n++] = par;
    p = *fim ? fim + 1 : fim;
  }
  return ck->n;
}

const unsigned char *clearkey_achar(const ClearKeys *ck, const unsigned char kid[16]) {
  for (int i = 0; ck && i < ck->n; i++)
    if (!memcmp(ck->p[i].kid, kid, 16)) return ck->p[i].key;
  return NULL;
}

void clearkey_hex(const unsigned char b[16], char *dst) {
  for (int i = 0; i < 16; i++) sprintf(dst + 2 * i, "%02x", b[i]);
  dst[32] = 0;
}

void clearkey_kids(const ClearKeys *ck, char *dst, size_t n) {
  size_t u = 0;
  if (!n) return;
  dst[0] = 0;
  for (int i = 0; ck && i < ck->n && u + 10 < n; i++) {
    char h[33];
    clearkey_hex(ck->p[i].kid, h);
    u += (size_t)snprintf(dst + u, n - u, "%s%.8s", i ? "," : "", h);
  }
}
