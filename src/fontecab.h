// CABECALHOS DE REPRODUCAO DE UMA FONTE DE ADDON (CNC Verse, 04/12).
//
// O NuvioTV (Android, ExoPlayer/OkHttp) manda SEMPRE um User-Agent de
// navegador quando o addon nao manda nenhum, e repete uma vez com
// "NuvioPlayer/1.0" quando o servidor recusa (403/428). Aqui cada player
// usava o seu proprio padrao (o do Samsung, o do uMS da LG, o Dalvik do
// Android), e o CDN recusava as fontes sem User-Agent do addon nos tres.
//
// So para fonte DE ADDON tocada direto: canal de addon na Live TV, playlist
// HLS, ou fonte com cabecalhos do addon. Debrid, torrent, Xtream, Stalker e
// M3U do usuario continuam exatamente como antes.
#ifndef NV_FONTECAB_H
#define NV_FONTECAB_H
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#define FONTECAB_UA_PADRAO "Mozilla/5.0 (Linux; Android 13; Android TV) AppleWebKit/537.36 " \
                           "(KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36"
#define FONTECAB_UA_RESERVA "NuvioPlayer/1.0"
#define FONTECAB_MAX 1024

// 1 quando `cabs` ("Nome: valor" por linha) traz o cabecalho `nome`.
// Cabecalhos para o player: os do addon mais o User-Agent padrao quando a
// regra vale (canal de addon, HLS, ou o addon mandou cabecalho sem UA).
// Devolve `dst` (sempre preenchido; igual a `cabs` quando nada muda).
// 1 quando o User-Agent em `cabs` e o padrao posto aqui (nao o do addon).
// Troca o User-Agent padrao pelo de reserva, no lugar. 1 se trocou.
// 1 quando o player desta plataforma nao consegue mandar algum cabecalho de
// `cabs` (Samsung: so User-Agent e Cookie; LG: Referer, User-Agent, Cookie).
// Sempre 0 no Android e no navegador.
// [fonte-cab] onde tipo host cabecalhos (so os nomes) ua rota. Sem URL inteira.
// Tipo pela extensao do caminho: "m3u8", "mpd", "mp4", "mkv", "ts" ou "outro".

// Implementacao no proprio cabecalho (static inline): os testes que incluem
// app.c nao precisam de mais um arquivo na linha de compilacao.

static inline const char *fontecabLinha(const char *cabs, const char *nome) {
  size_t k = strlen(nome);
  const char *p = cabs;
  while (p && *p) {
    while (*p == '\n' || *p == '\r' || *p == ' ') p++;
    if (!strncasecmp(p, nome, k) && p[k] == ':') return p;
    p = strchr(p, '\n');
  }
  return NULL;
}

static inline int fontecab_tem(const char *cabs, const char *nome) {
  return cabs && nome && *nome && fontecabLinha(cabs, nome) != NULL;
}

static inline const char *fontecab_tipo(const char *url) {
  const char *q, *b, *ext = NULL;
  size_t n;
  if (!url) return "outro";
  q = url + strcspn(url, "?#");
  for (b = q; b > url && b[-1] != '/'; b--) if (b[-1] == '.' && !ext) ext = b;
  if (!ext) return strstr(url, "m3u8") ? "m3u8" : "outro";
  n = (size_t)(q - ext);
  if (n == 4 && !strncasecmp(ext, "m3u8", 4)) return "m3u8";
  if (n == 3 && !strncasecmp(ext, "m3u", 3)) return "m3u8";
  if (n == 3 && !strncasecmp(ext, "mpd", 3)) return "mpd";
  if (n == 3 && (!strncasecmp(ext, "mp4", 3) || !strncasecmp(ext, "m4v", 3))) return "mp4";
  if (n == 3 && !strncasecmp(ext, "mkv", 3)) return "mkv";
  if (n == 2 && !strncasecmp(ext, "ts", 2)) return "ts";
  return strstr(url, "m3u8") ? "m3u8" : "outro";
}

// Debrid e servicos de arquivo do usuario: a regra nunca vale (o dono, 04/12:
// "debrid continua como esta").
static inline int fontecabDebrid(const char *url) {
  static const char *const H[] = { "debrid", "torbox", "premiumize", "debridlink",
                                   "offcloud", "put.io", NULL };
  char host[160];
  const char *h = strstr(url, "://"), *f;
  size_t k;
  if (!h) return 0;
  h += 3;
  f = h + strcspn(h, "/?#");
  k = (size_t)(f - h) < sizeof host - 1 ? (size_t)(f - h) : sizeof host - 1;
  memcpy(host, h, k); host[k] = 0;
  for (k = 0; host[k]; k++) if (host[k] >= 'A' && host[k] <= 'Z') host[k] += 32;
  for (k = 0; H[k]; k++) if (strstr(host, H[k])) return 1;
  return 0;
}

static inline const char *fontecab_player(const char *url, const char *cabs, int canalAddon,
                            char *dst, size_t n) {
  int aplicar;
  if (!dst || !n) return "";
  snprintf(dst, n, "%s", cabs ? cabs : "");
  if (!url || (strncmp(url, "http://", 7) && strncmp(url, "https://", 8))) return dst;
  if (fontecab_tem(dst, "User-Agent") || fontecabDebrid(url)) return dst;
  aplicar = canalAddon || dst[0] || !strcmp(fontecab_tipo(url), "m3u8");
  if (aplicar && strlen(dst) + sizeof FONTECAB_UA_PADRAO + 16 < n) {
    size_t u = strlen(dst);
    snprintf(dst + u, n - u, "%sUser-Agent: %s", u ? "\n" : "", FONTECAB_UA_PADRAO);
  }
  return dst;
}

static inline int fontecab_ua_padrao(const char *cabs) {
  const char *l = cabs ? fontecabLinha(cabs, "User-Agent") : NULL;
  if (!l) return 0;
  l += 11;
  while (*l == ' ' || *l == '\t') l++;
  return !strncmp(l, FONTECAB_UA_PADRAO, sizeof FONTECAB_UA_PADRAO - 1);
}

static inline int fontecab_usar_reserva(char *cabs, size_t n) {
  char *l, *fim, novo[FONTECAB_MAX];
  size_t antes;
  if (!fontecab_ua_padrao(cabs)) return 0;
  l = (char *)fontecabLinha(cabs, "User-Agent");
  fim = strchr(l, '\n');
  antes = (size_t)(l - cabs);
  snprintf(novo, sizeof novo, "%.*sUser-Agent: %s%s", (int)antes, cabs, FONTECAB_UA_RESERVA,
           fim ? fim : "");
  snprintf(cabs, n, "%s", novo);
  return 1;
}

static inline int fontecab_player_nao_manda(const char *cabs) {
#if defined(NV_TPK) || defined(NV_WEBOS) || defined(NV_FONTECAB_TESTE)
  const char *p = cabs;
  while (p && *p) {
    const char *f, *d;
    size_t k;
    while (*p == '\n' || *p == '\r' || *p == ' ') p++;
    f = p + strcspn(p, "\n");
    d = memchr(p, ':', (size_t)(f - p));
    if (d && d > p) {
      k = (size_t)(d - p);
      int ok = (k == 10 && !strncasecmp(p, "User-Agent", 10)) ||
               (k == 6 && !strncasecmp(p, "Cookie", 6)) ||
               (k >= 8 && !strncasecmp(p, "X-Nuvio-", 8));
#if defined(NV_WEBOS) || defined(NV_FONTECAB_TESTE_LG)
      ok = ok || (k == 7 && !strncasecmp(p, "Referer", 7)) || (k == 8 && !strncasecmp(p, "Referrer", 8));
#endif
      if (!ok) return 1;
    }
    p = *f ? f + 1 : f;
  }
  return 0;
#else
  (void)cabs;
  return 0;
#endif
}

static inline void fontecab_log(const char *onde, const char *url, const char *cabsAddon,
                  const char *cabsPlayer, const char *rota) {
  char host[96] = "", nomes[192] = "";
  const char *h = url ? strstr(url, "://") : NULL, *p = cabsAddon;
  size_t u = 0;
  if (h) {
    size_t k;
    h += 3;
    k = strcspn(h, "/?#:@");
    if (k >= sizeof host) k = sizeof host - 1;
    memcpy(host, h, k); host[k] = 0;
  }
  while (p && *p && u + 2 < sizeof nomes) {
    const char *d;
    size_t k;
    while (*p == '\n' || *p == '\r' || *p == ' ') p++;
    d = strchr(p, ':');
    if (!d) break;
    k = (size_t)(d - p);
    if (k > 40) k = 40;
    if (u + k + 2 >= sizeof nomes) break;
    if (u) nomes[u++] = ',';
    memcpy(nomes + u, p, k); u += k; nomes[u] = 0;
    p = strchr(d, '\n');
  }
  printf("[fonte-cab] %s: tipo=%s host=%s cabecalhos_addon=%s ua=%s rota=%s\n",
         onde ? onde : "?", fontecab_tipo(url), host[0] ? host : "?", nomes[0] ? nomes : "nenhum",
         fontecab_tem(cabsAddon, "User-Agent") ? "addon" :
         fontecab_ua_padrao(cabsPlayer) ? "padrao-nuviotv" : "player",
         rota ? rota : "direto");
  fflush(stdout);
}

#endif
