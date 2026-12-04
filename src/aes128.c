// AES-128 decifrar + CBC. Ver aes128.h.
//
// Por tabelas (Td0..Td3 + S-box inversa, 4,25 KB calculados uma vez): a versao
// byte a byte decifrava ~5 MB/s num x86 rapido, abaixo de um canal 1080p numa
// TV ARM fraca (Tizen 5.5). Esta e a forma "T-table" do FIPS-197 (cifra
// inversa equivalente), a mesma do rijndael-alg-fst.
#include "aes128.h"
#include <pthread.h>
#include <string.h>

static unsigned char sbox[256], inv[256];
static uint32_t td[4][256];
static pthread_once_t prontas = PTHREAD_ONCE_INIT;

static unsigned char xtime(unsigned char x) { return (unsigned char)((x << 1) ^ ((x & 0x80) ? 0x1b : 0)); }
static unsigned char mul(unsigned char a, unsigned char b) {
  unsigned char r = 0;
  while (b) { if (b & 1) r ^= a; a = xtime(a); b >>= 1; }
  return r;
}

static void tabelas(void) {
  // S-box pela definicao: inverso multiplicativo em GF(2^8) + afim.
  unsigned char p = 1, q = 1;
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
  // Td0[x] = InvMixColumns da coluna (InvSubBytes(x), 0, 0, 0); Td1..3 sao rotacoes.
  for (int i = 0; i < 256; i++) {
    unsigned char s = inv[i];
    uint32_t w = (uint32_t)mul(s, 14) << 24 | (uint32_t)mul(s, 9) << 16 | (uint32_t)mul(s, 13) << 8 | mul(s, 11);
    for (int k = 0; k < 4; k++) { td[k][i] = w; w = w >> 8 | w << 24; }
  }
}

static uint32_t ler32(const unsigned char *b) {
  return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
}
static void por32(unsigned char *b, uint32_t w) {
  b[0] = (unsigned char)(w >> 24); b[1] = (unsigned char)(w >> 16); b[2] = (unsigned char)(w >> 8); b[3] = (unsigned char)w;
}

void aes128_chave(Aes128 *a, const unsigned char chave[16]) {
  unsigned char rcon = 1, rk[176];
  pthread_once(&prontas, tabelas);
  memcpy(rk, chave, 16);
  for (int i = 16; i < 176; i += 4) {
    unsigned char t[4];
    memcpy(t, rk + i - 4, 4);
    if (i % 16 == 0) {
      unsigned char u = t[0];
      t[0] = (unsigned char)(sbox[t[1]] ^ rcon); t[1] = sbox[t[2]]; t[2] = sbox[t[3]]; t[3] = sbox[u];
      rcon = xtime(rcon);
    }
    for (int k = 0; k < 4; k++) rk[i + k] = (unsigned char)(rk[i - 16 + k] ^ t[k]);
  }
  // Chaves da cifra inversa equivalente: rodadas em ordem inversa, e
  // InvMixColumns nas rodadas 1..9 (Td[sbox[x]] = InvMixColumns de x).
  for (int r = 0; r <= 10; r++)
    for (int c = 0; c < 4; c++) {
      uint32_t w = ler32(rk + (10 - r) * 16 + c * 4);
      if (r && r < 10)
        w = td[0][sbox[w >> 24]] ^ td[1][sbox[(w >> 16) & 0xff]] ^ td[2][sbox[(w >> 8) & 0xff]] ^
            td[3][sbox[w & 0xff]];
      a->dk[r * 4 + c] = w;
    }
}

void aes128_decifrar_bloco(const Aes128 *a, unsigned char b[16]) {
  const uint32_t *k = a->dk;
  uint32_t s0 = ler32(b) ^ k[0], s1 = ler32(b + 4) ^ k[1], s2 = ler32(b + 8) ^ k[2], s3 = ler32(b + 12) ^ k[3];
  uint32_t t0, t1, t2, t3;
  for (int r = 1; r < 10; r++) {
    k += 4;
    t0 = td[0][s0 >> 24] ^ td[1][(s3 >> 16) & 0xff] ^ td[2][(s2 >> 8) & 0xff] ^ td[3][s1 & 0xff] ^ k[0];
    t1 = td[0][s1 >> 24] ^ td[1][(s0 >> 16) & 0xff] ^ td[2][(s3 >> 8) & 0xff] ^ td[3][s2 & 0xff] ^ k[1];
    t2 = td[0][s2 >> 24] ^ td[1][(s1 >> 16) & 0xff] ^ td[2][(s0 >> 8) & 0xff] ^ td[3][s3 & 0xff] ^ k[2];
    t3 = td[0][s3 >> 24] ^ td[1][(s2 >> 16) & 0xff] ^ td[2][(s1 >> 8) & 0xff] ^ td[3][s0 & 0xff] ^ k[3];
    s0 = t0; s1 = t1; s2 = t2; s3 = t3;
  }
  k += 4;
#define FIM(a0, a1, a2, a3, kk) \
  ((uint32_t)inv[(a0) >> 24] << 24 ^ (uint32_t)inv[((a1) >> 16) & 0xff] << 16 ^ \
   (uint32_t)inv[((a2) >> 8) & 0xff] << 8 ^ (uint32_t)inv[(a3) & 0xff] ^ (kk))
  por32(b, FIM(s0, s3, s2, s1, k[0]));
  por32(b + 4, FIM(s1, s0, s3, s2, k[1]));
  por32(b + 8, FIM(s2, s1, s0, s3, k[2]));
  por32(b + 12, FIM(s3, s2, s1, s0, k[3]));
#undef FIM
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
