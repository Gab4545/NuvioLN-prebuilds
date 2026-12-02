// The order the reader fetches subtitle points in after a jump (owner 16/11,
// Love Is War S3E02: after jumps to 1259-1320 s lines came up to 2.3 s late on
// TorBox's CDN). The window is [playhead - 8 s, playhead + ahead]; what is on
// screen now (from 3 s before the playhead) must come before the older part.
// Includes the module, like mkvass_limites.c: no threads, network or disk.
// A small body cap so the trim case below cuts at the 8 s minimum.
#define MKVASS_CORPO_MAX 8192L
#include "../src/mkvass.c"

static int falhas;
static void conferir(int ok, const char *caso) {
  printf("%s: %s\n", ok ? "ok" : "FALHA", caso);
  if (!ok) falhas++;
}

int main(void) {
  static Fio f;
  static Ponto p[40];
  int i, noJ, k;
  memset(&f, 0, sizeof f);
  f.escala = 1000000UL;            // 1 unit = 1 ms
  f.pontos = p; f.nPontos = 40; f.folgaJan = -1.0;
  // One point every second from 1290 s to 1329 s, all text blocks (rel >= 0).
  for (i = 0; i < 40; i++) { p[i].tempo = (unsigned long)(1290 + i) * 1000UL; p[i].rel = 10; p[i].cluster = 1000 + i; }

  // Jump to 1305 s: window 1297..1395 s.
  k = proximoPendente(&f, 1305.0 - MKVASS_ATRAS_SEG, 1305.0 + 90.0, &noJ);
  conferir(k >= 0 && noJ && segundosDe(&f, p[k].tempo) == 1302.0,
           "after a jump the first point is 3 s before the playhead (1302 s), not 8 s (1297 s)");

  // Everything from 1302 s on fetched: the older part [1297, 1302) comes next.
  for (i = 0; i < 40; i++) if (segundosDe(&f, p[i].tempo) >= 1302.0) p[i].colhido = 1;
  k = proximoPendente(&f, 1305.0 - MKVASS_ATRAS_SEG, 1305.0 + 90.0, &noJ);
  conferir(k >= 0 && noJ && segundosDe(&f, p[k].tempo) == 1297.0,
           "then the older part of the window, from its start (1297 s)");

  // All of the window fetched: nothing in it (the window case stops there).
  for (i = 0; i < 40; i++) p[i].colhido = 1;
  f.janela = 1;
  k = proximoPendente(&f, 1305.0 - MKVASS_ATRAS_SEG, 1305.0 + 90.0, &noJ);
  conferir(k < 0, "window fully fetched: no point left");

  // Body in window mode, a point before the window only: not offered.
  p[0].colhido = 0;
  k = proximoPendente(&f, 1305.0 - MKVASS_ATRAS_SEG, 1305.0 + 90.0, &noJ);
  conferir(k < 0, "window mode: a point behind the window waits");

  // Not in window mode: outside points still come (ahead first, else the nearest behind).
  f.janela = 0;
  k = proximoPendente(&f, 1305.0 - MKVASS_ATRAS_SEG, 1305.0 + 90.0, &noJ);
  conferir(k == 0 && !noJ, "whole-track mode: the point behind the window comes after it");

  // Playing from the start (no jump): the first pending point is the earliest.
  for (i = 0; i < 40; i++) p[i].colhido = 0;
  k = proximoPendente(&f, 1290.0 - MKVASS_ATRAS_SEG, 1290.0 + 90.0, &noJ);
  conferir(k == 0 && noJ, "at the window's start: the earliest point first");

  // --- Lines still on screen after a seek (owner 02/12/2026, log 20, Fate) ---
  // The index carries CueDuration: CuePoint at 1294 s, cluster 1, rel 10, 15 s.
  { static const unsigned char cue[] = {
      0xB3, 0x83, 0x13, 0xBE, 0xB0,                   // CueTime 1294000
      0xB7, 0x8D, 0xF7, 0x81, 0x01, 0xF1, 0x81, 0x01, // CueTrack 1, CueClusterPosition 1
                  0xF0, 0x81, 0x0A,                   // CueRelativePosition 10
                  0xB2, 0x82, 0x3A, 0x98 };           // CueDuration 15000
    static Fio g; ClVarre *daF = NULL, *doV = NULL; int nF = 0, cF = 0, nV = 0, cV = 0, semRel = 0, cap = 4;
    memset(&g, 0, sizeof g); g.faixa = 1; g.escala = 1000000UL;
    g.pontos = calloc(4, sizeof *g.pontos);
    conferir(cuePontoLer(&g, cue, (long)sizeof cue, &daF, &nF, &cF, &doV, &nV, &cV, &semRel, &cap) &&
             g.nPontos == 1 && g.pontos[0].tempo == 1294000UL && g.pontos[0].rel == 10 &&
             g.pontos[0].dur == 15000U && g.comDur == 1,
             "index: CueDuration read into the point");
    free(g.pontos); free(daF); free(doV); }

  // Window mode, playhead 1305 s after a seek. 1294 s lasts 15 s (until 1309):
  // still on screen though it started 11 s before. 1293 s ended at 1298 s, and
  // 1270 s (index point 0 moved there) lasts 60 s but is past the 30 s limit.
  for (i = 0; i < 40; i++) { p[i].colhido = 0; p[i].dur = 0; }
  f.janela = 1; f.comDur = 3;
  p[0].tempo = 1270000UL; p[0].dur = 60000U;
  p[3].dur = 5000U;
  p[4].dur = 15000U;
  k = proximoPendente(&f, 1305.0 - MKVASS_ATRAS_SEG, 1305.0 + 90.0, &noJ);
  conferir(k == 4 && noJ, "seek into a long line: the line still on screen (1294 s) comes first");
  p[4].colhido = 1;
  k = proximoPendente(&f, 1305.0 - MKVASS_ATRAS_SEG, 1305.0 + 90.0, &noJ);
  conferir(k >= 0 && segundosDe(&f, p[k].tempo) == 1302.0,
           "then the usual order; lines that ended, or older than 30 s, are not fetched");
  p[4].colhido = 0;
  f.janela = 0;
  k = proximoPendente(&f, 1305.0 - MKVASS_ATRAS_SEG, 1305.0 + 90.0, &noJ);
  conferir(k == 4 && noJ, "whole-track mode: the line still on screen comes first too");
  // Over 64 points the search skips ahead to 30 s before the playhead.
  { static Ponto q[400];
    for (i = 0; i < 400; i++) { q[i].tempo = (unsigned long)(1000 + i) * 1000UL; q[i].rel = 10; q[i].cluster = 1000 + i; }
    q[290].dur = 20000U;   // 1290 s until 1310 s
    f.pontos = q; f.nPontos = 400; f.janela = 1;
    k = proximoPendente(&f, 1305.0 - MKVASS_ATRAS_SEG, 1305.0 + 90.0, &noJ);
    conferir(k == 290 && noJ, "long index: the line still on screen is found after the skip ahead");
    q[290].colhido = 1;
    k = proximoPendente(&f, 1305.0 - MKVASS_ATRAS_SEG, 1305.0 + 90.0, &noJ);
    conferir(k == 302 && noJ, "long index: then 3 s before the playhead, as before");
    f.pontos = p; f.nPontos = 40; }

  // The trim (despejar) keeps the line still on screen, and its point stays
  // fetched; the other lines before the cut leave with their points.
  { char a[24], b[24], linha[160], *achou; int fora = 0, ficou = 0;
    for (i = 0; i < 40; i++) { p[i].tempo = (unsigned long)(1290 + i) * 1000UL; p[i].colhido = 1; }
    f.nColhidos = 40; f.janela = 1;
    free(f.corpo); f.corpo = NULL; f.corpoTam = f.corpoCap = 0;
    montarCabecalho(&f, (const unsigned char *)"[Script Info]\n", 14);
    for (i = 0; i < 40; i++) {
      double ini = 1290.0 + i, fim = i == 4 ? 1309.0 : ini + 1.0;
      tempoAss(ini, a, sizeof a); tempoAss(fim, b, sizeof b);
      snprintf(linha, sizeof linha, "Dialogue: 0,%s,%s,Default,,0,0,0,,line %d padding padding padding padding padding padding\n", a, b, i);
      corpoAnexar(&f, linha, strlen(linha));
    }
    despejar(&f, 1305.0);
    tempoAss(1294.0, a, sizeof a);
    snprintf(linha, sizeof linha, "Dialogue: 0,%s,", a);
    achou = strstr(f.corpo, linha);
    for (i = 0; i < 7; i++) { if (i == 4) ficou = p[i].colhido == 1; else fora += p[i].colhido == 0; }
    conferir(achou && ficou, "trim: the line still on screen (1294 s) and its point stay");
    conferir(fora == 6 && !strstr(f.corpo, "line 3 ") && !strstr(f.corpo, "line 5 "),
             "trim: the other lines before the cut leave with their points");
    conferir(strstr(f.corpo, "line 30 ") != NULL, "trim: the window itself stays");
    free(f.corpo); f.corpo = NULL; }

  printf(falhas ? "mkvass_ordem: FAIL\n" : "mkvass_ordem: ok\n");
  return falhas ? 1 : 0;
}
