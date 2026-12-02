#define _GNU_SOURCE
// FONTS SERVED AS EMPTY SPACE (#17, KeijoMika; Hidden mode added in the fix-up).
//
// The TV player never uses an MKV's embedded fonts; the app's subtitle reader
// fetches them from the CDN itself. So the local server answers the
// Attachments bytes with an EBML Void of the same length from RAM, and the CDN
// is never asked for them. Log 16 (S95C, Tizen 9, Hidden mode): ~6.6 MB of
// fonts relayed for nothing on every open; Tizen 5 (Void mode): 43 MB / 8 s.
//
// End to end, in BOTH modes: the real local server (mkvfix.c + rede.c) in
// front of tests/mkvfix_adiantar_server.py. One Range crossing the fonts must
// come back as the file's bytes before them, a 9-byte Void header + zeros over
// them, and the file's bytes after them; the fake CDN's log must show no
// request inside the fonts.
#include "mkvfix.h"
#include "rede.h"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

int debrid_tb_link(int usenet, int item, int file, char *dst, unsigned n) {
  (void)usenet; (void)item; (void)file; if (n) dst[0] = 0; return 0;
}

static int falhas;
static void ok(int c, const char *m) { printf("%s %s\n", c ? "ok  " : "FAIL", m); fflush(stdout); if (!c) falhas++; }

static long el8(unsigned char *o, uint32_t id, const unsigned char *p, long n) {
  long k = 0;
  int w = id > 0xFFFFFF ? 4 : id > 0xFFFF ? 3 : id > 0xFF ? 2 : 1;
  for (int i = w - 1; i >= 0; i--) o[k++] = (unsigned char)(id >> (8 * i));
  o[k++] = 0x01;
  for (int i = 6; i >= 0; i--) o[k++] = (unsigned char)((unsigned long long)n >> (8 * i));
  if (p) memcpy(o + k, p, (size_t)n);
  return k + n;
}
static long seek(unsigned char *o, uint32_t alvo, uint32_t pos) {
  unsigned char a[4] = { alvo >> 24, alvo >> 16, alvo >> 8, alvo }, b[4] = { pos >> 24, pos >> 16, pos >> 8, pos };
  unsigned char v[64]; long n = 0;
  n += el8(v + n, 0x53AB, a, 4);
  n += el8(v + n, 0x53AC, b, 4);
  return el8(o, 0x4DBB, v, n);
}
static long entrada(unsigned char *o, unsigned num, unsigned tipo, const char *codec) {
  unsigned char v[256], nb = (unsigned char)num, tb = (unsigned char)tipo;
  long n = 0;
  n += el8(v + n, 0xD7, &nb, 1);
  n += el8(v + n, 0x83, &tb, 1);
  n += el8(v + n, 0x86, (const unsigned char *)codec, (long)strlen(codec));
  return el8(o, 0xAE, v, n);
}
// The fake CDN's bytes outside head.bin (tests/mkvfix_adiantar_server.py).
static unsigned char padrao(int64_t pos) { return (unsigned char)((pos * 7 + 3) % 251); }

// One Range through the local server; the body in *out. Returns its length.
static long pedir(const char *url, int64_t lo, int64_t hi, unsigned char **out) {
  int porta = 0, s; char path[256] = "/", req[512];
  struct sockaddr_in a;
  size_t cap = (size_t)(hi - lo + 1) + 65536, n = 0;
  unsigned char *buf = malloc(cap), *corpo;
  ssize_t r;
  if (sscanf(url, "http://127.0.0.1:%d%255s", &porta, path) < 1) return -1;
  s = socket(AF_INET, SOCK_STREAM, 0);
  memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons((uint16_t)porta);
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (connect(s, (struct sockaddr *)&a, sizeof a)) { close(s); return -1; }
  snprintf(req, sizeof req, "GET %s HTTP/1.1\r\nHost: 127.0.0.1\r\nRange: bytes=%lld-%lld\r\nConnection: close\r\n\r\n",
           path, (long long)lo, (long long)hi);
  if (send(s, req, strlen(req), 0) < 0) { close(s); return -1; }
  while (n < cap && (r = recv(s, buf + n, cap - n, 0)) > 0) n += (size_t)r;
  close(s);
  corpo = (unsigned char *)memmem(buf, n, "\r\n\r\n", 4);
  if (!corpo) { free(buf); return -1; }
  corpo += 4;
  *out = malloc(n - (size_t)(corpo - buf) + 1);
  memcpy(*out, corpo, n - (size_t)(corpo - buf));
  r = (ssize_t)(n - (size_t)(corpo - buf));
  free(buf);
  return (long)r;
}

int main(int argc, char **argv) {
  const long ATT = 1024L * 1024;   // fonts: 1 MB of Attachments payload
  unsigned char head[8192], trk[1024], sh[256];
  long k = 0, nt = 0, segIni, shIni, trkRel = 200, attRel = 4096;
  int64_t attIni, attFim;
  char orig[256], p[512];
  FILE *f;
  if (argc < 3) return 2;

  nt += entrada(trk + nt, 1, 1, "V_MPEG4/ISO/AVC");
  nt += entrada(trk + nt, 2, 0x11, "S_TEXT/ASS");

  k += el8(head, 0x1A45DFA3, (const unsigned char *)"\x42\x82\x88matroska", 11);
  head[k++] = 0x18; head[k++] = 0x53; head[k++] = 0x80; head[k++] = 0x67; head[k++] = 0x01;
  memset(head + k, 0xFF, 7); k += 7;
  segIni = shIni = k;
  { long m = 0, vz;
    m += seek(sh + m, 0x1654AE6Bu, (uint32_t)trkRel);
    m += seek(sh + m, 0x1941A469u, (uint32_t)attRel);
    m += seek(sh + m, 0x1C53BB6Bu, (uint32_t)(60L * 1024 * 1024));
    k += el8(head + k, 0x114D9B74u, sh, m);
    vz = trkRel - (k - shIni) - 9; k += el8(head + k, 0xEC, NULL, vz); memset(head + k - vz, 0, (size_t)vz); }
  if (k - segIni != trkRel) { printf("FAIL layout (%ld)\n", k - segIni); return 1; }
  k += el8(head + k, 0x1654AE6Bu, trk, nt);
  { long vz = attRel - (k - segIni) - 9; k += el8(head + k, 0xEC, NULL, vz); memset(head + k - vz, 0, (size_t)vz); }
  if (k - segIni != attRel) { printf("FAIL layout att (%ld)\n", k - segIni); return 1; }
  // The Attachments header only: its 1 MB payload is the fake CDN's pattern.
  attIni = k;
  head[k++] = 0x19; head[k++] = 0x41; head[k++] = 0xA4; head[k++] = 0x69; head[k++] = 0x01;
  for (int i = 6; i >= 0; i--) head[k++] = (unsigned char)((unsigned long long)ATT >> (8 * i));
  attFim = attIni + 12 + ATT - 1;
  snprintf(p, sizeof p, "%s/head.bin", argv[1]);
  f = fopen(p, "wb"); fwrite(head, 1, (size_t)k, f); fclose(f);

  for (int modo = 0; modo < 2; modo++) {
    const char *nome = modo ? "Void (Tizen 4-6)" : "Hidden (Tizen 7+)";
    char u[256], linha[64], msg[160];
    unsigned char *b = NULL;
    long n, erros = 0, dentro = 0;
    int64_t lo = attIni - 1000, hi = attFim + 5000;
    snprintf(orig, sizeof orig, "http://127.0.0.1:%s/f%d.mkv", argv[2], modo);
    snprintf(p, sizeof p, "%s/pedidos.txt", argv[1]);
    remove(p);
    mkvfix_modo_ass(modo ? MKVFIX_ASS_ANULAR : MKVFIX_ASS_ESCONDER);
    mkvfix_sondar(orig, "", NULL);
    for (int i = 0; i < 300 && mkvfix_estado() == MKVFIX_SONDANDO; i++) usleep(50000);
    snprintf(msg, sizeof msg, "%s: the ASS track is kept from the TV", nome);
    ok(mkvfix_ocultas() == 1, msg);
    snprintf(msg, sizeof msg, "%s: the local server is up", nome);
    ok(mkvfix_url(u, sizeof u), msg);
    remove(p);   // only what the TV's Range costs from here on
    n = pedir(u, lo, hi, &b);
    snprintf(msg, sizeof msg, "%s: the whole Range comes back (%ld of %lld bytes)", nome, n, (long long)(hi - lo + 1));
    ok(n == hi - lo + 1, msg);
    if (n == hi - lo + 1) {
      for (int64_t pos = lo; pos < attIni; pos++)
        if (b[pos - lo] != (pos < k ? head[pos] : padrao(pos))) erros++;
      snprintf(msg, sizeof msg, "%s: the bytes before the fonts are the file's", nome);
      ok(erros == 0, msg);
      { const unsigned char *v = b + (attIni - lo);
        uint64_t tam = 0; erros = 0;
        for (int i = 2; i < 9; i++) tam = tam << 8 | v[i];
        snprintf(msg, sizeof msg, "%s: the fonts become one Void of the same length", nome);
        ok(v[0] == 0xEC && v[1] == 0x01 && (int64_t)tam + 9 == attFim - attIni + 1, msg);
        for (int64_t i = 9; i <= attFim - attIni; i++) if (v[i]) erros++;
        snprintf(msg, sizeof msg, "%s: ... filled with zeros", nome);
        ok(erros == 0, msg); }
      erros = 0;
      for (int64_t pos = attFim + 1; pos <= hi; pos++) if (b[pos - lo] != padrao(pos)) erros++;
      snprintf(msg, sizeof msg, "%s: the bytes after the fonts are the file's", nome);
      ok(erros == 0, msg);
    }
    free(b);
    // No CDN request may start inside the fonts. (The piece before them is an
    // open-ended Range the server hangs up on at the fonts' first byte.)
    if ((f = fopen(p, "r"))) {
      while (fgets(linha, sizeof linha, f)) {
        long long a0, a1;
        if (sscanf(linha, "%lld %lld", &a0, &a1) == 2 && a0 >= attIni && a0 <= attFim) dentro++;
      }
      fclose(f);
    }
    snprintf(msg, sizeof msg, "%s: the CDN is never asked for the fonts", nome);
    ok(dentro == 0, msg);
    mkvfix_parar();
  }
  printf(falhas ? "mkvfix_att_local: %d FAIL\n" : "mkvfix_att_local: ok\n", falhas);
  return falhas != 0;
}
