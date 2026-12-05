// CLEARKEY: keys from the source URL or the add-on's behaviorHints. See clearkey.h.
#include "clearkey.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <pthread.h>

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
  return clearkey_de_pares(v, ck);
}

int clearkey_de_pares(const char *txt, ClearKeys *ck) {
  const char *p;
  memset(ck, 0, sizeof *ck);
  for (p = txt ? txt : ""; *p && ck->n < CLEARKEY_MAX;) {
    const char *fim = p + strcspn(p, ",;"), *d;
    ClearKeyPar par;
    while (*p == ' ') p++;
    d = p < fim ? memchr(p, ':', (size_t)(fim - p)) : NULL;
    if (d && ckLer16(p, (size_t)(d - p), par.kid) && ckLer16(d + 1, (size_t)(fim - d - 1), par.key) &&
        !clearkey_achar(ck, par.kid))
      ck->p[ck->n++] = par;
    p = *fim ? fim + 1 : fim;
  }
  return ck->n;
}

void clearkey_texto(const ClearKeys *ck, char *dst, size_t n) {
  size_t u = 0;
  if (!n) return;
  dst[0] = 0;
  for (int i = 0; ck && i < ck->n && u + 67 < n; i++) {
    char k[33], v[33];
    clearkey_hex(ck->p[i].kid, k); clearkey_hex(ck->p[i].key, v);
    u += (size_t)snprintf(dst + u, n - u, "%s%s:%s", i ? "," : "", k, v);
  }
}

// --- registry: the add-on's behaviorHints.clearKeys, by source URL ----------
// Memory only. The URL is kept as a 64-bit FNV-1a hash: no URL, token or key
// ever goes to disk or to a log from here.
#define CK_REG 32
static struct { unsigned long long h; ClearKeys ck; } ckReg[CK_REG];
static int ckRegProx;
static pthread_mutex_t ckTrava = PTHREAD_MUTEX_INITIALIZER;

static unsigned long long ckHash(const char *s) {
  unsigned long long h = 1469598103934665603ULL;
  for (; *s; s++) { h ^= (unsigned char)*s; h *= 1099511628211ULL; }
  return h ? h : 1;
}

int clearkey_registrar(const char *url, const char *pares) {
  ClearKeys ck;
  unsigned long long h;
  int i, novo = 1;
  if (!url || !*url || !clearkey_de_pares(pares, &ck)) return 0;
  ck.addon = 1;
  h = ckHash(url);
  pthread_mutex_lock(&ckTrava);
  for (i = 0; i < CK_REG; i++)
    if (ckReg[i].h == h) {
      novo = memcmp(&ckReg[i].ck, &ck, sizeof ck) != 0;
      ckReg[i].ck = ck;
      break;
    }
  if (i == CK_REG) { ckReg[ckRegProx].h = h; ckReg[ckRegProx].ck = ck; ckRegProx = (ckRegProx + 1) % CK_REG; }
  pthread_mutex_unlock(&ckTrava);
  if (novo) {
    char kids[96];
    clearkey_kids(&ck, kids, sizeof kids);
    printf("[clearkey] fonte do addon com %d chave(s) em behaviorHints (kid %s)\n", ck.n, kids);
    fflush(stdout);
  }
  return ck.n;
}

int clearkey_do_registro(const char *url, ClearKeys *ck) {
  unsigned long long h;
  memset(ck, 0, sizeof *ck);
  if (!url || !*url) return 0;
  h = ckHash(url);
  pthread_mutex_lock(&ckTrava);
  for (int i = 0; i < CK_REG; i++) if (ckReg[i].h == h) { *ck = ckReg[i].ck; break; }
  pthread_mutex_unlock(&ckTrava);
  return ck->n;
}

int clearkey_da_fonte(const char *url, ClearKeys *ck) {
  return clearkey_da_url(url, ck) || clearkey_do_registro(url, ck);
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
