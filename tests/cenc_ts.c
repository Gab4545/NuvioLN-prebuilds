// tests/cenc_ts.sh: src/cenc_ts.c over the ClearKey fixture (tests/cenc_fixture.py).
// usage: cenc_ts <video dir> <audio dir or -> <url with clearkey=> <out.ts>
#include "cenc_ts.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static FILE *out;
static int sai(void *u, const unsigned char *b, size_t n) { (void)u; return fwrite(b, 1, n, out) == n; }
static unsigned char *ler(const char *d, const char *f, size_t *n) {
  char p[512];
  FILE *a;
  unsigned char *b;
  snprintf(p, sizeof p, "%s/%s", d, f);
  if (!(a = fopen(p, "rb"))) return NULL;
  fseek(a, 0, SEEK_END); *n = (size_t)ftell(a); rewind(a);
  b = malloc(*n ? *n : 1);
  if (fread(b, 1, *n, a) != *n) { free(b); b = NULL; }
  fclose(a);
  return b;
}
int main(int argc, char **argv) {
  size_t nv = 0, na = 0;
  unsigned char *iv, *ia = NULL;
  ClearKeys ck;
  CencTs *c;
  char m[200], d[400];
  int k, total = 0, temAudio;
  if (argc != 5) return 2;
  temAudio = strcmp(argv[2], "-") != 0;
  iv = ler(argv[1], "init.mp4", &nv);
  if (temAudio) ia = ler(argv[2], "init.mp4", &na);
  clearkey_da_url(argv[3], &ck);
  out = fopen(argv[4], "wb");
  c = cencts_abrir(iv, nv, ia, na, &ck, sai, NULL, m, sizeof m);
  if (!c) { printf("abrir: %s\n", m); return 1; }
  cencts_descrever(c, d, sizeof d);
  printf("%s\n", d);
  for (k = 0; k < 64; k++) {
    char nome[32];
    size_t n;
    unsigned char *s;
    int r, lidos = 0;
    snprintf(nome, sizeof nome, "seg%d.m4s", k);
    if ((s = ler(argv[1], nome, &n))) { r = cencts_segmento(c, 0, s, n); free(s); lidos++; if (r < 0) return 3; total += r; }
    if (temAudio && (s = ler(argv[2], nome, &n))) { r = cencts_segmento(c, 1, s, n); free(s); lidos++; if (r < 0) return 3; total += r; }
    if (!lidos) break;
  }
  printf("pacotes=%d cifrados=%ld fora_de_ordem=%ld erro=%s\n", total, cencts_cifrados(c),
         cencts_fora_de_ordem(c), cencts_erro(c));
  cencts_fechar(c);
  fclose(out);
  return 0;
}
