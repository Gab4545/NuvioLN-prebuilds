// tests/cenc_ts.sh: the Live TV proxy over a ClearKey CENC fMP4 HLS (CNC Verse
// JioTV+, 05/12). argv[1] = http base of the fixture server, argv[2] = work dir.
#include "../src/proxyts.c"
#include "../src/streams.h"
#include <assert.h>
int ajustes_livetv_resolucao(void) { return 0; }
static int falhas;
#define OK(c, m) do { if (c) printf("ok  %s\n", m); else { printf("FALHOU %s\n", m); falhas++; } } while (0)

#define KV "3c78887036795a119afaab68e94818d5:00112233445566778899aabbccddeeff"
#define KA "8dfc8dae041853e2ba021f0c4f014dc8:ffeeddccbbaa99887766554433221100"

static long baixar(const char *url, int segundos, const char *arq) {
  char cmd[NV_MEDIA_URL_MAX + 400];
  FILE *f;
  long n;
  snprintf(cmd, sizeof cmd, "curl -s --max-time %d -o '%s' '%s'", segundos, arq, url);
  if (system(cmd) == -1) return -1;
  f = fopen(arq, "rb");
  if (!f) return 0;
  fseek(f, 0, SEEK_END); n = ftell(f); fclose(f);
  return n;
}

int main(int argc, char **argv) {
  char url[NV_MEDIA_URL_MAX], fonte[NV_MEDIA_URL_MAX], arq[512];
  ClearKeys ck;
  PxLista *l = malloc(sizeof *l);
  long n;
  if (argc != 3 || !l) return 2;

  // --- pxHost: o host da URL para o log, nunca usuario e senha ---------------
  { char h[96];
    OK(!strcmp(pxHost("http://usu:senha@painel.tv:8080/live/a.m3u8", h, sizeof h), "painel.tv") &&
       !strcmp(pxHost("https://cdn.x/a@b/seg.m4s?t=1", h, sizeof h), "cdn.x") &&
       !strcmp(pxHost("http://usu@cdn.y/v.mpd", h, sizeof h), "cdn.y"), "pxHost: so o host, sem usuario e senha"); }

  // --- clearkey_da_url ----------------------------------------------------
  OK(clearkey_da_url("http://h/d/master.m3u8?d=x&clearkey=" KV "," KA "&h_User-Agent=a", &ck) == 2 &&
     ck.p[1].kid[0] == 0x8d && ck.p[1].key[15] == 0x00 && ck.p[0].key[0] == 0x00 && ck.p[0].key[1] == 0x11,
     "clearkey: dois pares hex no meio da query");
  OK(clearkey_da_url("http://h/m?clearkey=3c78887036795a119afaab68e94818d5%3A00112233445566778899aabbccddeeff%2C"
                     "8dfc8dae041853e2ba021f0c4f014dc8%3Affeeddccbbaa99887766554433221100", &ck) == 2,
     "clearkey: ':' e ',' codificados (%3A, %2C)");
  // base64url (sem padding) do KID 3c788870... e da chave 00112233...
  OK(clearkey_da_url("http://h/m?clearkey=PHiIcDZ5WhGa-qto6UgY1Q:ABEiM0RVZneImaq7zN3u_w", &ck) == 1 &&
     ck.p[0].kid[0] == 0x3c && ck.p[0].kid[10] == 0xab && ck.p[0].key[15] == 0xff, "clearkey: base64url");
  OK(clearkey_da_url("http://h/m?clearkey=3c788870-3679-5a11-9afa-ab68e94818d5:00112233445566778899aabbccddeeff", &ck) == 1,
     "clearkey: KID com tracos de UUID");
  OK(clearkey_da_url("http://h/m?clearkey=zz:00," KV, &ck) == 1, "clearkey: par invalido pulado, o valido fica");
  OK(clearkey_da_url("http://h/m?xclearkey=" KV, &ck) == 0 && clearkey_da_url("http://h/m", &ck) == 0 &&
     clearkey_da_url(NULL, &ck) == 0, "clearkey: sem o parametro (ou outro nome) nao ha chave");
  { char kids[64];
    clearkey_da_url("http://h/m?clearkey=" KV "," KA, &ck);
    clearkey_kids(&ck, kids, sizeof kids);
    OK(!strcmp(kids, "3c788870,8dfc8dae") && !strstr(kids, "0011"), "clearkey: log so com o comeco dos KIDs"); }

  // --- pxLer: master com audio a parte, playlist fMP4 com EXT-X-KEY ClearKey --
  assert(pxLer("#EXTM3U\n#EXT-X-VERSION:6\n"
               "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"aud\",NAME=\"en\",DEFAULT=NO,URI=\"a2/media.m3u8\"\n"
               "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"aud\",NAME=\"hi\",LANGUAGE=\"hi\",DEFAULT=YES,URI=\"a/media.m3u8\"\n"
               "#EXT-X-MEDIA:TYPE=SUBTITLES,GROUP-ID=\"s\",URI=\"s.m3u8\"\n"
               "#EXT-X-STREAM-INF:BANDWIDTH=1000000,RESOLUTION=640x360,AUDIO=\"aud\"\nv/media.m3u8\n",
               "http://h/d/master.m3u8?clearkey=x", l));
  OK(l->mestre && !strcmp(l->uri[0], "http://h/d/v/media.m3u8") && !strcmp(l->audio, "http://h/d/a/media.m3u8"),
     "pxLer: variante e o audio DEFAULT do grupo dela");
  assert(pxLer("#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=1\nv.m3u8\n", "http://h/m.m3u8", l));
  OK(l->mestre && !l->audio[0], "pxLer: variante sem AUDIO= (audio junto) nao escolhe audio");
  assert(pxLer("#EXTM3U\n#EXT-X-TARGETDURATION:2\n#EXT-X-MEDIA-SEQUENCE:7\n"
               "#EXT-X-KEY:METHOD=SAMPLE-AES-CTR,KEYFORMAT=\"urn:uuid:e2719d58-a985-b3c9-781a-b030af78d30e\",URI=\"data:text/plain;base64,AA\"\n"
               "#EXT-X-MAP:URI=\"init.mp4\"\n#EXTINF:2,\ns0.m4s\n#EXTINF:2,\ns1.m4s\n"
               "#EXT-X-MAP:URI=\"init2.mp4\"\n#EXTINF:2,\ns2.m4s\n",
               "http://h/v/media.m3u8", l));
  OK(l->fmp4 && l->cifrado && l->n == 3 && l->nMapas == 2 && l->segMapa[0] == 0 && l->segMapa[2] == 1 &&
     !strcmp(l->mapa[1], "http://h/v/init2.mp4"), "pxLer: EXT-X-MAP de cada segmento");
  OK(!strcmp(l->chaveMetodo, "SAMPLE-AES-CTR") && strstr(l->chaveFormato, "e2719d58") && !strcmp(l->chaveEsquema, "data"),
     "pxLer: METHOD, KEYFORMAT e esquema da URI da EXT-X-KEY guardados para o log");

  // --- o proxy ponta a ponta ------------------------------------------------
  OK(cencts_disponivel(), "FFmpeg desta build tem mov + mpegts");
  snprintf(fonte, sizeof fonte, "%s/master.m3u8?d=x&clearkey=" KV "," KA "&h_User-Agent=OTT", argv[1]);
  assert(proxyts_url(fonte, url, sizeof url));
  snprintf(arq, sizeof arq, "%s/proxy.ts", argv[2]);
  n = baixar(url, 8, arq);
  { FILE *f = fopen(arq, "rb");
    unsigned char *b = malloc(n > 0 ? (size_t)n : 1);
    long bons = 0;
    if (f && n > 0 && fread(b, 1, (size_t)n, f) == (size_t)n)
      for (long i = 0; i + 188 <= n; i += 188) if (b[i] == 0x47) bons++;
    if (f) fclose(f);
    OK(n > 100000 && n % 188 == 0 && bons == n / 188 && pxPid(b) == 0,
       "clearkey pelo proxy: TS continuo, alinhado, abre com o PAT");
    free(b); }
  proxyts_parar();

  // Sem clearkey= na fonte: o proxy recusa como antes (e diz por que).
  snprintf(fonte, sizeof fonte, "%s/master.m3u8", argv[1]);
  assert(proxyts_url(fonte, url, sizeof url));
  snprintf(arq, sizeof arq, "%s/semchave.ts", argv[2]);
  n = baixar(url, 4, arq);
  OK(n < 188 * 10, "sem chave na URL: nenhum TS (o app tenta a fonte direto)");
  proxyts_parar();

  // --- behaviorHints.clearKeys (o campo do NuvioTV): as tres formas ----------
  { Stream *v = NULL;
    char js[4096];
    int n2;
    snprintf(js, sizeof js,
      "{\"streams\":["
      "{\"name\":\"obj\",\"url\":\"http://h/obj.mpd\",\"behaviorHints\":{\"clearKeys\":{"
        "\"3c78887036795a119afaab68e94818d5\":\"00112233445566778899aabbccddeeff\","
        "\"8dfc8dae041853e2ba021f0c4f014dc8\":\"ffeeddccbbaa99887766554433221100\"}}},"
      "{\"name\":\"arr\",\"url\":\"http://h/arr.mpd\",\"behaviorHints\":{\"clearKeys\":["
        "{\"kid\":\"PHiIcDZ5WhGa-qto6UgY1Q\",\"k\":\"ABEiM0RVZneImaq7zN3u\\/w==\"},{\"kid\":\"x\"}]}},"
      "{\"name\":\"txt\",\"url\":\"http://h/txt.mpd\",\"behaviorHints\":{\"clearKeys\":\"" KV ";" KA "\"}},"
      "{\"name\":\"ruim\",\"url\":\"http://h/ruim.mpd\",\"behaviorHints\":{\"clearKeys\":{\"zz\":\"00\"}}},"
      "{\"name\":\"nada\",\"url\":\"http://h/nada.mpd\",\"behaviorHints\":{\"proxyHeaders\":{\"request\":{\"clearKeys\":\"" KV "\"}}}},"
      "{\"name\":\"live\",\"url\":\"%s/live.mpd\",\"behaviorHints\":{\"clearKeys\":\"" KV "," KA "\"}}"
      "]}", argv[1]);
    n2 = stream_extrair(js, "CNC", &v);
    OK(n2 == 6, "behaviorHints: as seis fontes lidas");
    OK(clearkey_do_registro("http://h/obj.mpd", &ck) == 2 && ck.addon && ck.p[1].kid[0] == 0x8d, "behaviorHints: objeto {kid: chave}");
    OK(clearkey_do_registro("http://h/arr.mpd", &ck) == 1 && ck.p[0].kid[0] == 0x3c && ck.p[0].key[15] == 0xff,
       "behaviorHints: lista [{kid, k}] (base64, \\/ escapado; par incompleto pulado)");
    OK(clearkey_do_registro("http://h/txt.mpd", &ck) == 2, "behaviorHints: texto kid:chave;kid:chave");
    OK(!clearkey_do_registro("http://h/ruim.mpd", &ck) && !clearkey_do_registro("http://h/nada.mpd", &ck) &&
       !clearkey_do_registro("http://h/outra.mpd", &ck), "behaviorHints: invalido, aninhado ou outra URL nao tem chave");
    OK(clearkey_da_fonte("http://h/obj.mpd?clearkey=" KV, &ck) == 1 && !ck.addon,
       "clearkey_da_fonte: a URL vem antes do addon");
    { char t[200]; clearkey_do_registro("http://h/txt.mpd", &ck); clearkey_texto(&ck, t, sizeof t);
      OK(!strcmp(t, KV "," KA), "clearkey_texto: hex kid:chave para o Android"); }
    free(v); }

  // --- DASH ao vivo pelo proxy: chaves do addon (behaviorHints) -------------
  snprintf(fonte, sizeof fonte, "%s/live.mpd", argv[1]);
  assert(proxyts_url(fonte, url, sizeof url));
  snprintf(arq, sizeof arq, "%s/dash.ts", argv[2]);
  n = baixar(url, 8, arq);
  { FILE *f = fopen(arq, "rb");
    unsigned char *b = malloc(n > 0 ? (size_t)n : 1);
    long bons = 0;
    if (f && n > 0 && fread(b, 1, (size_t)n, f) == (size_t)n)
      for (long i = 0; i + 188 <= n; i += 188) if (b[i] == 0x47) bons++;
    if (f) fclose(f);
    OK(n > 50000 && n % 188 == 0 && bons == n / 188 && pxPid(b) == 0,
       "dash pelo proxy (chaves do addon): TS continuo, alinhado, abre com o PAT");
    free(b); }
  proxyts_parar();

  // O mesmo MPD com clearkey= na URL (sem registro para ela).
  snprintf(fonte, sizeof fonte, "%s/live.mpd?clearkey=" KV "," KA, argv[1]);
  assert(proxyts_url(fonte, url, sizeof url));
  snprintf(arq, sizeof arq, "%s/dashurl.ts", argv[2]);
  n = baixar(url, 8, arq);
  OK(n > 50000 && n % 188 == 0, "dash pelo proxy (chaves na URL): TS");
  proxyts_parar();

  // MPD sem chave nenhuma: o player vai direto, como antes.
  snprintf(fonte, sizeof fonte, "%s/live.mpd?semchave=1", argv[1]);
  assert(proxyts_url(fonte, url, sizeof url));
  snprintf(arq, sizeof arq, "%s/dashsem.ts", argv[2]);
  n = baixar(url, 4, arq);
  OK(n < 188 * 10, "dash sem chave: redireciona o player (sem TS do proxy)");
  proxyts_parar();

  free(l);
  printf(falhas ? "proxyts clearkey: %d FALHA(S)\n" : "proxyts clearkey: tudo ok\n", falhas);
  return falhas != 0;
}
