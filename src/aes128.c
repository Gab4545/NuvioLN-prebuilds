// AES-128 decifrar + CBC. Ver aes128.h. Tabelas calculadas na primeira chamada.
#include "aes128.h"
#include <string.h>

static unsigned char sbox[256], inv[256];
static int prontas;

static unsigned char xtime(unsigned char x) { return (unsigned char)((x << 1) ^ ((x & 0x80) ? 0x1b : 0)); }
static unsigned char mul(unsigned char a, unsigned char b) {
  unsigned char r = 0;
  while (b) { if (b & 1) r ^= a; a = xtime(a); b >>= 1; }
  return r;
}

static void tabelas(void) {
  // S-box pela definicao: inverso multiplicativo em GF(2^8) + afim.
  unsigned char p = 1, q = 1;
  if (prontas) return;
  do {
    unsigned char x;
    p = (unsigned char)(p ^ (p << 1) ^ ((p & 0x80) ? 0x1b : 0));
    q ^= (unsigned char)(q << 1); q ^= (unsigned char)(q << 2); q ^= (unsigned char)(q << 4);
    if (q & 0x80) q ^= 0x09;
    x = (unsigned char)(q ^ (q << 1 | q >> 7) ^ (q << 2 | q >> 6) ^ (q << 3 | q >> 5) ^ (q << 4 | q >> 4));
    sbox[p] = (unsigned char)(x ^ 0x63);
  } while (p != 1);
  sbox[0] = 0x63;
  for (int i = 0; i < 256; i++) inv[sbox[i]] = (unsigned char)i;
  prontas = 1;
}

void aes128_chave(Aes128 *a, const unsigned char chave[16]) {
  unsigned char rcon = 1;
  tabelas();
  memcpy(a->rk, chave, 16);
  for (int i = 16; i < 176; i += 4) {
    unsigned char t[4];
    memcpy(t, a->rk + i - 4, 4);
    if (i % 16 == 0) {
      unsigned char u = t[0];
      t[0] = (unsigned char)(sbox[t[1]] ^ rcon); t[1] = sbox[t[2]]; t[2] = sbox[t[3]]; t[3] = sbox[u];
      rcon = xtime(rcon);
    }
    for (int k = 0; k < 4; k++) a->rk[i + k] = (unsigned char)(a->rk[i - 16 + k] ^ t[k]);
  }
}

static void somaChave(unsigned char *b, const unsigned char *k) { for (int i = 0; i < 16; i++) b[i] ^= k[i]; }

void aes128_decifrar_bloco(const Aes128 *a, unsigned char b[16]) {
  unsigned char t[16];
  somaChave(b, a->rk + 160);
  for (int r = 9; r >= 0; r--) {
    // InvShiftRows + InvSubBytes (estado em colunas: b[c*4 + linha]).
    for (int c = 0; c < 4; c++)
      for (int l = 0; l < 4; l++) t[((c + l) % 4) * 4 + l] = inv[b[c * 4 + l]];
    memcpy(b, t, 16);
    somaChave(b, a->rk + r * 16);
    if (r) {
      for (int c = 0; c < 4; c++) {
        unsigned char *s = b + c * 4, a0 = s[0], a1 = s[1], a2 = s[2], a3 = s[3];
        s[0] = (unsigned char)(mul(a0, 14) ^ mul(a1, 11) ^ mul(a2, 13) ^ mul(a3, 9));
        s[1] = (unsigned char)(mul(a0, 9) ^ mul(a1, 14) ^ mul(a2, 11) ^ mul(a3, 13));
        s[2] = (unsigned char)(mul(a0, 13) ^ mul(a1, 9) ^ mul(a2, 14) ^ mul(a3, 11));
        s[3] = (unsigned char)(mul(a0, 11) ^ mul(a1, 13) ^ mul(a2, 9) ^ mul(a3, 14));
      }
    }
  }
}

void aes128_cbc_decifrar(const Aes128 *a, const unsigned char iv[16], unsigned char *d, size_t n) {
  unsigned char ant[16], este[16];
  memcpy(ant, iv, 16);
  for (size_t i = 0; i + 16 <= n; i += 16) {
    memcpy(este, d + i, 16);
    aes128_decifrar_bloco(a, d + i);
    for (int k = 0; k < 16; k++) d[i + k] ^= ant[k];
    memcpy(ant, este, 16);
  }
}

size_t aes128_sem_pkcs7(const unsigned char *d, size_t n) {
  unsigned p;
  if (n < 16) return n;
  p = d[n - 1];
  if (!p || p > 16) return n;
  for (unsigned i = 1; i <= p; i++) if (d[n - i] != p) return n;
  return n - p;
}
