// PROXY DE TS DA LIVE TV. Ver proxyts.h para o porque.
#include "mediaurl.h"
#include "proxyts.h"
#include <string.h>

int proxyts_candidata(const char *url, int mp4) {
  const char *q;
  size_t n;
  if (!url || mp4) return 0;
  if (strncmp(url, "http://", 7) && strncmp(url, "https://", 8)) return 0;
  // A extensao do caminho, sem a query: ".../video.mp4?token=..." e arquivo.
  q = strchr(url, '?');
  n = q ? (size_t)(q - url) : strlen(url);
  if (n >= 4 && (!strncmp(url + n - 4, ".mp4", 4) || !strncmp(url + n - 4, ".mkv", 4))) return 0;
  return 1;
}

#if defined(__EMSCRIPTEN__) || defined(NV_ANDROID)
void proxyts_definir_cabecalhos(const char *c) { (void)c; }
void proxyts_relay_cabecalhos(const char *c) { (void)c; }
int  proxyts_redirecionou(void) { return 0; }
int  proxyts_disponivel(void) { return 0; }
int  proxyts_url(const char *f, char *s, size_t n) { (void)f; (void)s; (void)n; return 0; }
void proxyts_parar(void) {}
int  proxyts_e_url(const char *u) { (void)u; return 0; }
const char *proxyts_resolver(const char *url, char *buf, size_t n) {
  (void)buf; (void)n;
  return url && (!strncmp(url, PROXYTS_PREFIXO, 8) || !strncmp(url, PROXYTS_RELAY, 8)) ? url + 8 : url;
}
#else

#include "rede.h"
#include "livetv_regras.h"
#include "fontecab.h"
#include "aes128.h"
#include "cenc_ts.h"
#include "clearkey.h"
#include "mpd.h"
#include <ctype.h>
// Keep the network proxy independent of SDL headers.
extern int ajustes_livetv_resolucao(void);
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0   // Mac: SO_NOSIGPIPE no socket
#endif

#define PX_SEG_MAX      64        // segmentos lidos de uma playlist
#define PX_SEG_TETO     (48L << 20)  // um segmento nunca passa disto
#define PX_PONTA        3         // comeca 3 segmentos antes do fim (como os players)
#define PX_SEM_NOVO_S   40        // sem segmento novo por isto: a fonte morreu
#define PX_FALHAS_MAX   6         // pedidos de playlist seguidos que falharam

static pthread_mutex_t trava = PTHREAD_MUTEX_INITIALIZER;
static int sockOuvir = -1, porta;
static char fonteAtual[NV_MEDIA_URL_MAX];
// Cabecalhos do addon: os pendentes (proxima sessao) e os da sessao em curso.
static char cabsPendentes[FONTECAB_MAX], cabsAtual[FONTECAB_MAX];
static atomic_uint sessaoAtual, sessaoRedirecionada;
// O download do segmento em curso, para a troca de canal cortar na hora (a
// conta de 1 tela recusaria o canal novo com o velho ainda baixando).
static volatile int *cancelarEmCurso;

// --- playlist -----------------------------------------------------------------
typedef struct {
  int  alvo;            // EXT-X-TARGETDURATION (s)
  long seq0;            // EXT-X-MEDIA-SEQUENCE
  int  n;
  char uri[PX_SEG_MAX][1024];
  int  mestre;          // e master playlist: uri[0] e a variante escolhida
  int  fim;             // EXT-X-ENDLIST
  // O que o proxy NAO converte (#283): segmento cifrado (EXT-X-KEY com METHOD
  // diferente de NONE) e segmento fMP4 (EXT-X-MAP). Os dois chegariam ao uMS
  // como lixo; o certo e encerrar e deixar o app tentar a fonte direto.
  int  cifrado, fmp4;
  // AES-128 (CNC Verse JioTV+, 04/12): o proxy decifra. chave[segChave[i]]
  // e a URI da chave do segmento i (-1 = segmento em claro); IV do tag, ou o
  // numero de sequencia quando o tag nao traz IV.
  int  aes, nChaves;
  char chave[4][1024];
  signed char segChave[PX_SEG_MAX];
  unsigned char segIv[PX_SEG_MAX][16], segTemIv[PX_SEG_MAX];
  // fMP4 (CNC Verse ClearKey, 05/12): mapa[segMapa[i]] e o init (EXT-X-MAP)
  // do segmento i. `audio`: a trilha de audio a parte (EXT-X-MEDIA) da
  // variante escolhida, vazia quando o audio vem junto do video.
  int nMapas;
  char mapa[4][1024];
  signed char segMapa[PX_SEG_MAX];
  char audio[1024], grupoAudio[64];
  // Para o log: a primeira EXT-X-KEY cifrada (METHOD, KEYFORMAT, esquema da URI).
  char chaveMetodo[24], chaveFormato[64], chaveEsquema[12];
  // DASH (mpd.c): cada segmento tem o seu id ($Number$ ou $Time$) em vez de
  // seq0 + i, porque a janela do MPD nao numera os segmentos.
  int ids;
  long long segId[PX_SEG_MAX];
} PxLista;

// "Nome: valor" por linha -> vetor terminado em NULL para rede.h (ate 7).
// As linhas X-Nuvio-* sao recados do app ao player, nunca vao ao servidor.
static const char *const *pxVetor(char *copia, const char **v) {
  char *l, *ctx = NULL;
  int k = 0;
  for (l = strtok_r(copia, "\n", &ctx); l && k < 11; l = strtok_r(NULL, "\n", &ctx))
    if (*l && strncasecmp(l, "X-Nuvio-", 8)) v[k++] = l;
  v[k] = NULL;
  return k ? v : NULL;
}

static void pxJuntar(const char *base, const char *rel, char *dst, size_t n) {
  size_t semQuery = strcspn(base, "?"), barra = 0, i;
  if (!strncmp(rel, "http://", 7) || !strncmp(rel, "https://", 8)) { snprintf(dst, n, "%s", rel); return; }
  if (rel[0] == '/') {
    const char *h = strstr(base, "://"), *b = h ? strchr(h + 3, '/') : NULL;
    snprintf(dst, n, "%.*s%s", b ? (int)(b - base) : (int)strlen(base), base, rel);
    return;
  }
  for (i = 0; i < semQuery; i++) if (base[i] == '/') barra = i;
  snprintf(dst, n, "%.*s/%s", (int)barra, base, rel);
}

// Valor de um atributo de tag HLS (NOME=valor ou NOME="valor"). 1 se achou.
static int pxAtributo(const char *linha, const char *nome, char *d, size_t n) {
  size_t k = strlen(nome);
  const char *p = linha;
  while ((p = strstr(p, nome)) != NULL) {
    if ((p == linha || p[-1] == ':' || p[-1] == ',') && p[k] == '=') {
      const char *v = p + k + 1, *f;
      if (*v == '"') { v++; f = strchr(v, '"'); if (!f) f = v + strlen(v); }
      else f = v + strcspn(v, ",");
      snprintf(d, n, "%.*s", (int)(f - v), v);
      return 1;
    }
    p += k;
  }
  return 0;
}

static int pxHex16(const char *s, unsigned char d[16]) {
  size_t k;
  if (!strncasecmp(s, "0x", 2)) s += 2;
  k = strlen(s);
  if (!k || k > 32) return 0;
  memset(d, 0, 16);
  for (size_t i = 0; i < k; i++) {
    int c = s[k - 1 - i], v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 :
                              c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
    if (v < 0) return 0;
    d[15 - i / 2] |= (unsigned char)(i % 2 ? v << 4 : v);
  }
  return 1;
}

// Parse a media/master playlist. Automatic uses the highest variant; an
// explicit resolution uses the nearest height. Re-read settings on each open.
static int pxLer(const char *texto, const char *base, PxLista *l) {
  const char *p = texto;
  int proximaEhVariante = 0, altura = 0, melhorAltura = -1;
  int alvo = nv_res_opcao_altura(ajustes_livetv_resolucao()), melhorDif = 1 << 30;
  long banda = 0, melhorBanda = -1;
  int chaveAtual = -1, temIv = 0, mapaAtual = -1, nAudios = 0;
  unsigned char iv[16] = {0};
  char grupoPendente[64] = "";
  struct { char grupo[64], uri[1024]; int padrao; } audios[6];
  memset(l, 0, sizeof *l);
  l->alvo = 6;
  if (!texto || strncmp(texto, "#EXTM3U", 7)) return 0;
  while (p && *p) {
    size_t k = strcspn(p, "\r\n");
    char linha[1024];
    snprintf(linha, sizeof linha, "%.*s", (int)(k < sizeof linha ? k : sizeof linha - 1), p);
    if (!strncmp(linha, "#EXT-X-TARGETDURATION:", 22)) l->alvo = atoi(linha + 22);
    else if (!strncmp(linha, "#EXT-X-MEDIA-SEQUENCE:", 22)) l->seq0 = atol(linha + 22);
    else if (!strncmp(linha, "#EXT-X-ENDLIST", 14)) l->fim = 1;
    else if (!strncmp(linha, "#EXT-X-KEY:", 11)) {
      char metodo[24] = "", uri[1024] = "", ivTxt[48] = "";
      pxAtributo(linha + 11, "METHOD", metodo, sizeof metodo);
      chaveAtual = -1; temIv = 0;
      if (strcmp(metodo, "NONE") && !l->chaveMetodo[0]) {
        char u[1024] = "";
        snprintf(l->chaveMetodo, sizeof l->chaveMetodo, "%s", metodo[0] ? metodo : "?");
        pxAtributo(linha + 11, "KEYFORMAT", l->chaveFormato, sizeof l->chaveFormato);
        if (pxAtributo(linha + 11, "URI", u, sizeof u)) {
          size_t k = strcspn(u, ":/");
          snprintf(l->chaveEsquema, sizeof l->chaveEsquema, "%.*s", u[k] == ':' && k < 11 ? (int)k : 3,
                   u[k] == ':' && k < 11 ? u : "rel");
        }
      }
      if (!strcmp(metodo, "NONE")) {}
      else if (!strcmp(metodo, "AES-128") && pxAtributo(linha + 11, "URI", uri, sizeof uri) && uri[0] &&
               strncmp(uri, "skd:", 4) && strncmp(uri, "data:", 5)) {
        char abs[1024];
        int k;
        pxJuntar(base, uri, abs, sizeof abs);
        for (k = 0; k < l->nChaves && strcmp(l->chave[k], abs); k++) {}
        if (k == l->nChaves && k < 4) snprintf(l->chave[l->nChaves++], sizeof l->chave[0], "%s", abs);
        if (k < 4) { chaveAtual = k; l->aes = 1; }
        else l->cifrado = 1;
        if (pxAtributo(linha + 11, "IV", ivTxt, sizeof ivTxt)) temIv = pxHex16(ivTxt, iv);
      } else l->cifrado = 1;   // SAMPLE-AES e outros: o proxy nao decifra
    }
    else if (!strncmp(linha, "#EXT-X-MAP:", 11)) {
      char uri[1024] = "", abs[1024];
      int k;
      l->fmp4 = 1;
      if (pxAtributo(linha + 11, "URI", uri, sizeof uri) && uri[0]) {
        pxJuntar(base, uri, abs, sizeof abs);
        for (k = 0; k < l->nMapas && strcmp(l->mapa[k], abs); k++) {}
        if (k == l->nMapas && k < 4) snprintf(l->mapa[l->nMapas++], sizeof l->mapa[0], "%s", abs);
        mapaAtual = k < 4 ? k : -1;
      }
    }
    else if (!strncmp(linha, "#EXT-X-MEDIA:", 13)) {
      char tipo[16] = "", uri[1024] = "", sim[8] = "";
      pxAtributo(linha + 13, "TYPE", tipo, sizeof tipo);
      if (!strcmp(tipo, "AUDIO") && pxAtributo(linha + 13, "URI", uri, sizeof uri) && uri[0] && nAudios < 6) {
        pxAtributo(linha + 13, "GROUP-ID", audios[nAudios].grupo, sizeof audios[0].grupo);
        audios[nAudios].padrao = pxAtributo(linha + 13, "DEFAULT", sim, sizeof sim) && !strcmp(sim, "YES");
        pxJuntar(base, uri, audios[nAudios].uri, sizeof audios[0].uri);
        nAudios++;
      }
    }
    else if (!strncmp(linha, "#EXT-X-STREAM-INF", 17)) {
      const char *r = strstr(linha, "RESOLUTION="), *b = strstr(linha, "BANDWIDTH=");
      int largura;
      grupoPendente[0] = 0;
      pxAtributo(linha + 18, "AUDIO", grupoPendente, sizeof grupoPendente);
      altura = 0; banda = b ? atol(b + 10) : 0;
      if (r) sscanf(r + 11, "%dx%d", &largura, &altura);
      proximaEhVariante = 1;
    }
    else if (linha[0] && linha[0] != '#') {
      if (proximaEhVariante) {
        int dif = abs(altura - alvo);
        if (!l->mestre || (alvo ? dif < melhorDif :
            altura > melhorAltura || (altura == melhorAltura && banda > melhorBanda))) {
          melhorAltura = altura; melhorBanda = banda; melhorDif = dif;
          l->mestre = 1; pxJuntar(base, linha, l->uri[0], sizeof l->uri[0]); l->n = 1;
          snprintf(l->grupoAudio, sizeof l->grupoAudio, "%s", grupoPendente);
        }
        proximaEhVariante = 0;
      } else if (!l->mestre && l->n < PX_SEG_MAX) {
        pxJuntar(base, linha, l->uri[l->n], sizeof l->uri[0]);
        l->segChave[l->n] = (signed char)chaveAtual;
        l->segTemIv[l->n] = (unsigned char)temIv;
        memcpy(l->segIv[l->n], iv, 16);
        l->segMapa[l->n] = (signed char)mapaAtual;
        l->n++;
      }
    }
    p += k;
    while (*p == '\r' || *p == '\n') p++;
  }
  if (l->alvo < 1) l->alvo = 1;
  if (l->alvo > 15) l->alvo = 15;
  // Audio a parte da variante: o DEFAULT=YES do grupo dela, senao o primeiro
  // do grupo. Variante sem AUDIO= traz o audio junto (nada aqui).
  if (l->mestre && l->grupoAudio[0]) {
    int escolhido = -1;
    for (int i = 0; i < nAudios; i++)
      if (!strcmp(audios[i].grupo, l->grupoAudio) && (escolhido < 0 || (audios[i].padrao && !audios[escolhido].padrao)))
        escolhido = i;
    if (escolhido >= 0) snprintf(l->audio, sizeof l->audio, "%s", audios[escolhido].uri);
  }
  return l->n > 0;
}

// --- MPEG-TS ------------------------------------------------------------------
// Guarda o PAT e o PMT do segmento (o ultimo visto) para repor no comeco de um
// segmento que nao comece por eles.
typedef struct { unsigned char pat[188], pmt[188]; int temPat, temPmt, pmtPid; } PxTabelas;

static int pxPid(const unsigned char *k) { return ((k[1] & 0x1F) << 8) | k[2]; }

static void pxColher(const unsigned char *b, long n, PxTabelas *t) {
  long i;
  for (i = 0; i + 188 <= n; i += 188) {
    const unsigned char *k = b + i;
    int pid;
    if (k[0] != 0x47) break;
    pid = pxPid(k);
    if (pid == 0 && (k[1] & 0x40)) {
      int af = (k[3] >> 4) & 3, off = 4 + (af == 3 ? 1 + k[4] : 0), p, sl, j;
      if (off >= 187) continue;
      p = off + 1 + k[off];
      if (p + 12 > 188 || k[p] != 0) continue;
      sl = ((k[p + 1] & 0x0F) << 8) | k[p + 2];
      for (j = p + 8; j + 4 <= p + 3 + sl - 4 && j + 4 <= 188; j += 4)
        if ((k[j] << 8 | k[j + 1]) != 0) { t->pmtPid = ((k[j + 2] & 0x1F) << 8) | k[j + 3]; break; }
      memcpy(t->pat, k, 188); t->temPat = 1;
    } else if (t->pmtPid && pid == t->pmtPid && (k[1] & 0x40)) {
      memcpy(t->pmt, k, 188); t->temPmt = 1;
    }
    if (t->temPat && t->temPmt && i > 188 * 64) break;
  }
}

// Onde comecam os pacotes alinhados (pode haver lixo antes); -1 = nao e TS.
static long pxInicio(const unsigned char *b, long n) {
  long i;
  for (i = 0; i < 188 && i + 376 < n; i++)
    if (b[i] == 0x47 && b[i + 188] == 0x47 && b[i + 376] == 0x47) return i;
  return -1;
}

// --- envio ----------------------------------------------------------------------
static int pxEnviar(int s, const void *b, size_t n) {
  const char *p = b;
  while (n) {
    ssize_t r = send(s, p, n, MSG_NOSIGNAL);
    if (r < 0 && errno == EINTR) continue;
    if (r <= 0) return 0;
    p += r; n -= (size_t)r;
  }
  return 1;
}

typedef struct PxFluxo PxFluxo;
typedef struct PxConexao {
  int s; unsigned sessao; char fonte[NV_MEDIA_URL_MAX]; volatile int cancelar;
  PxFluxo *fluxo;
  struct PxConexao *proxima;
  uint64_t pos;
  int proteger;                    // cursor entregue, protegido por fluxo->trava
} PxConexao;

// O uMS faz mais de um GET durante o mesmo load (sonda e leitura). Uma
// segunda conexao nao pode fechar a primeira: isso virava endOfStream depois
// de 10..20s na C4. Uma ingestao HLS alimenta todos os leitores locais.
#define PX_BUFFER ((16U << 20) / 188 * 188)
#define PX_BLOCO (188U * 256)
struct PxFluxo {
  pthread_mutex_t trava;
  pthread_cond_t chegou;
  unsigned char *buffer;
  uint64_t inicio, fim;
  uint64_t segmentos[64];
  unsigned nSegmentos;
  PxTabelas tabelas;
  unsigned refs;                    // protegido pela trava global
  int encerrado, leitores;
  PxConexao *clientes;
  time_t semLeitorDesde;
  char lista[4096];
  char cabs[FONTECAB_MAX];          // os do addon, para playlist e segmentos
  ClearKeys ck;                     // clearkey= da fonte ou behaviorHints (CNC Verse, 05/12)
  int dash;                         // a fonte e um MPD (DASH ao vivo, com chaves)
  PxConexao produtor;
};
static PxFluxo *fluxoAtual;
static uint64_t pxCursorInicio(const PxFluxo *f);

static void pxFluxoDestruir(PxFluxo *f) {
  pthread_cond_destroy(&f->chegou);
  pthread_mutex_destroy(&f->trava);
  free(f->buffer); free(f);
}

static void pxFluxoSoltar(PxFluxo *f) {
  int destruir;
  pthread_mutex_lock(&trava);
  destruir = --f->refs == 0;
  pthread_mutex_unlock(&trava);
  if (destruir) pxFluxoDestruir(f);
}

// Chamado com trava global; produtor/leitores conservam suas referencias.
static void pxFluxoParar(void) {
  PxFluxo *f = fluxoAtual;
  if (!f) return;
  fluxoAtual = NULL;
  __atomic_store_n(&f->produtor.cancelar, 1, __ATOMIC_RELEASE);
  pthread_mutex_lock(&f->trava);
  f->encerrado = 1; pthread_cond_broadcast(&f->chegou);
  pthread_mutex_unlock(&f->trava);
  if (--f->refs == 0) pxFluxoDestruir(f);
}

static int pxViva(const PxConexao *c) {
  if (__atomic_load_n(&c->cancelar, __ATOMIC_ACQUIRE) || atomic_load(&sessaoAtual) != c->sessao) return 0;
  if (c->s < 0 && c->fluxo) {
    int ocioso;
    pthread_mutex_lock(&c->fluxo->trava);
    ocioso = c->fluxo->semLeitorDesde && time(NULL) - c->fluxo->semLeitorDesde >= 3;
    pthread_mutex_unlock(&c->fluxo->trava);
    if (ocioso) return 0;
  }
  return 1;
}

static void pxDormir(const PxConexao *c, int ms) {
  while (ms > 0 && pxViva(c)) { usleep(100 * 1000); ms -= 100; }
}

// GET com os cabecalhos do addon. Um 403/428 com o User-Agent padrao (posto
// pelo app, fontecab.h) repete UMA vez com "NuvioPlayer/1.0", como o NuvioTV,
// e a troca fica em `cabs` para o resto da sessao.
static char *pxBaixarCab(const char *url, int segundos, char *cabs, size_t ncabs, long maxBytes,
                         volatile int *cancelado, long *n, RedeMedida *md) {
  int volta;
  for (volta = 0; volta < 2; volta++) {
    char copia[FONTECAB_MAX];
    const char *v[12];
    RedeControle ctl;
    char *b;
    memset(md, 0, sizeof *md);
    ctl.max_bytes = maxBytes; ctl.cancelado = cancelado;
    snprintf(copia, sizeof copia, "%s", cabs ? cabs : "");
    *n = 0;
    b = rede_baixar_bin_medido_controle(url, segundos, pxVetor(copia, v), &ctl, n, md);
    if ((md->status == 403 || md->status == 428) && !volta && cabs && fontecab_usar_reserva(cabs, ncabs)) {
      printf("[proxy-ts] HTTP %d com o User-Agent padrao: repetindo com %s\n", md->status, FONTECAB_UA_RESERVA);
      fflush(stdout);
      free(b);
      continue;
    }
    return b;
  }
  return NULL;
}

// A playlist (de midia) ao vivo, com a variante resolvida. `final` recebe o
// endereco depois dos redirecionamentos — e a base dos segmentos.
//
// COM CABECALHOS DO ADDON (#283) o pedido sai por rede_baixar_bin_medido_
// controle, que os aceita mas nao diz o endereco final: a base dos segmentos
// e o endereco pedido. O redirecionamento da FONTE ja foi resolvido uma vez em
// pxAtender (rede_url_final_cab), e e esse endereco que chega aqui.
// `audio` (opcional) recebe a trilha de audio a parte que a master indicou.
static int pxPlaylist(const char *url, char *cabs, size_t ncabs, PxLista *l, char *final, size_t nf,
                      char *audio, size_t na) {
  char atual[NV_MEDIA_URL_MAX];
  int volta;
  if (audio && na) audio[0] = 0;
  snprintf(atual, sizeof atual, "%s", url);
  for (volta = 0; volta < 3; volta++) {
    long n = 0;
    int st = 0, er = 0;
    char fin[NV_MEDIA_URL_MAX];
    char *b;
    fin[0] = 0;
    if (cabs && *cabs) {
      RedeMedida md;
      b = pxBaixarCab(atual, 8, cabs, ncabs, 1048576, NULL, &n, &md);
      if (b && (md.status < 200 || md.status >= 300)) { free(b); b = NULL; }
    } else
      b = rede_baixar_trecho_st(atual, 8, 0, 1048575, &n, &st, &er, fin, sizeof fin);
    if (!b || n <= 0) { free(b); return 0; }
    if (fin[0]) snprintf(atual, sizeof atual, "%s", fin);
    if (!pxLer(b, atual, l)) { free(b); return 0; }
    free(b);
    if (!l->mestre) { snprintf(final, nf, "%s", atual); return 1; }
    if (audio && na && l->audio[0] && !audio[0]) snprintf(audio, na, "%s", l->audio);
    snprintf(atual, sizeof atual, "%s", l->uri[0]);
  }
  return 0;
}

static void pxInicioSegmento(PxFluxo *f) {
  pthread_mutex_lock(&f->trava);
  f->segmentos[f->nSegmentos++ % 64] = f->fim;
  pthread_mutex_unlock(&f->trava);
}

static int pxEntregar(PxConexao *c, const void *b, size_t n) {
  PxFluxo *f = c->fluxo;
  const unsigned char *p = b;
  while (n) {
    size_t guardar = n < PX_BLOCO ? n : PX_BLOCO, off, primeira;
    uint64_t limite;
    struct timespec prazo;
    pthread_mutex_lock(&f->trava);
    limite = f->fim + guardar > PX_BUFFER ? f->fim + guardar - PX_BUFFER : 0;
    clock_gettime(CLOCK_REALTIME, &prazo); prazo.tv_nsec += 250000000;
    if (prazo.tv_nsec >= 1000000000) { prazo.tv_nsec -= 1000000000; prazo.tv_sec++; }
    for (;;) {
      uint64_t maisAdiantado = 0;
      int ativos = 0, r;
      PxConexao *leitor;
      for (leitor = f->clientes; leitor; leitor = leitor->proxima)
        if (leitor->proteger) {
          ativos++;
          if (leitor->pos > maisAdiantado) maisAdiantado = leitor->pos;
        }
      if (!ativos || maisAdiantado >= limite || f->encerrado) break;
      // Destravar permite ao leitor ativo consumir o comeco de um segmento
      // maior que o ring. Uma sonda parada nao prende o fluxo indefinidamente.
      r = pthread_cond_timedwait(&f->chegou, &f->trava, &prazo);
      if (r == ETIMEDOUT) {
        for (leitor = f->clientes; leitor; leitor = leitor->proxima)
          if (leitor->pos < limite) leitor->proteger = 0;
        break;
      }
    }
    if (f->encerrado) { pthread_mutex_unlock(&f->trava); return 0; }
    off = (size_t)(f->fim % PX_BUFFER);
    primeira = guardar < PX_BUFFER - off ? guardar : PX_BUFFER - off;
    memcpy(f->buffer + off, p, primeira);
    memcpy(f->buffer, p + primeira, guardar - primeira);
    f->fim += guardar;
    if (f->fim - f->inicio > PX_BUFFER) f->inicio = f->fim - PX_BUFFER;
    pthread_cond_broadcast(&f->chegou);
    pthread_mutex_unlock(&f->trava);
    p += guardar; n -= guardar;
  }
  return 1;
}

// A chave AES-128 (16 bytes) de `uri`, buscada uma vez por sessao.
typedef struct { char uri[1024]; unsigned char k[16]; } PxChave;
static const unsigned char *pxChave(PxConexao *c, const char *uri, char *cabs, size_t ncabs,
                                    PxChave *cache, int *nCache) {
  long n = 0;
  RedeMedida md;
  unsigned char *b;
  const char *h = strstr(uri, "://");
  for (int i = 0; i < *nCache; i++) if (!strcmp(cache[i].uri, uri)) return cache[i].k;
  b = (unsigned char *)pxBaixarCab(uri, 8, cabs, ncabs, 4096, &c->cancelar, &n, &md);
  h = h ? h + 3 : uri;
  if (!b || n != 16 || md.status < 200 || md.status >= 300) {
    printf("[proxy-ts] HLS AES-128: chave de %.*s falhou (HTTP %d, %ld B)\n",
           (int)strcspn(h, "/?#:@"), h, md.status, n);
    fflush(stdout);
    free(b);
    return NULL;
  }
  if (*nCache == 4) { memmove(cache, cache + 1, 3 * sizeof *cache); (*nCache)--; }
  snprintf(cache[*nCache].uri, sizeof cache[0].uri, "%s", uri);
  memcpy(cache[*nCache].k, b, 16);
  free(b);
  printf("[proxy-ts] HLS AES-128: chave de %.*s OK (16 B)\n", (int)strcspn(h, "/?#:@"), h);
  fflush(stdout);
  return cache[(*nCache)++].k;
}

// --- ClearKey (CNC Verse JioTV+, 05/12) ------------------------------------
// O conversor do addon entrega HLS fMP4 ainda cifrado (CENC) e as chaves vem
// na URL da fonte (clearkey=). O player da Samsung/LG nao recebe ClearKey e
// o Tizen 4-5.5 recusa fMP4 (PR 29): cada segmento vai com o seu init ao
// demuxer mov do FFmpeg com a chave (cenc_ts.c) e sai como TS continuo, video
// e audio (trilha a parte) intercalados, pelo mesmo fluxo de sempre.
typedef struct { PxConexao *c; PxTabelas tab; long bytes; } PxSaidaCenc;

static int pxSaidaCenc(void *u, const unsigned char *b, size_t n) {
  PxSaidaCenc *s = u;
  pxColher(b, (long)n, &s->tab);
  if (s->tab.temPat && s->tab.temPmt) {
    pthread_mutex_lock(&s->c->fluxo->trava);
    s->c->fluxo->tabelas = s->tab;
    pthread_mutex_unlock(&s->c->fluxo->trava);
  }
  if (!pxEntregar(s->c, b, n)) return 0;
  s->bytes += (long)n;
  return 1;
}

static unsigned char *pxBaixarCancelavel(PxConexao *c, const char *url, int segundos, char *cabs, size_t ncabs,
                                         long teto, long *n, RedeMedida *md) {
  unsigned char *b;
  pthread_mutex_lock(&trava); cancelarEmCurso = &c->cancelar; pthread_mutex_unlock(&trava);
  b = (unsigned char *)pxBaixarCab(url, segundos, cabs, ncabs, teto, &c->cancelar, n, md);
  pthread_mutex_lock(&trava); if (cancelarEmCurso == &c->cancelar) cancelarEmCurso = NULL; pthread_mutex_unlock(&trava);
  return b;
}

static const char *pxHost(const char *url, char *d, size_t n) {
  const char *h = url ? strstr(url, "://") : NULL;
  const char *a;
  h = h ? h + 3 : (url ? url : "");
  // "usuario:senha@host" (Xtream): so o host vai para o log.
  a = memchr(h, '@', strcspn(h, "/?#"));
  if (a) h = a + 1;
  snprintf(d, n, "%.*s", (int)strcspn(h, "/?#:@"), h);
  return d;
}

static int pxMpdListas(PxConexao *c, const char *url, char *cabs, size_t ncabs, PxLista *lv, PxLista *la,
                       int *temAudio, char *desc, size_t nd, char *erro, size_t ne);

// HLS fMP4 (urlMpd NULL; audio a parte em urlAudio) ou DASH (urlMpd: o MPD da
// as duas trilhas, a de audio em laDash, NULL quando o audio vem no video).
static void pxHlsCenc(PxConexao *c, const char *urlLista, char *cabs, size_t ncabs, PxLista *lv,
                      PxLista *laDash, const char *urlMpd,
                      const char *urlAudio, const ClearKeys *ck, long *segsOut, long *bytesOut) {
  PxLista *la = NULL, *lista[2];
  CencTs *ct = NULL;
  PxSaidaCenc saida;
  char mapa[2][1024], kids[96], desc[400], motivo[160], host[96];
  long long ultimo[2] = { -1, -1 };
  long segs = 0, errosSeg = 0;
  int temAudio = urlMpd ? laDash != NULL : urlAudio && *urlAudio, falhas = 0, primeira = 1, t;
  time_t desdeNovo = time(NULL), t0 = time(NULL);
  memset(&saida, 0, sizeof saida);
  saida.c = c;
  mapa[0][0] = mapa[1][0] = 0;
  clearkey_kids(ck, kids, sizeof kids);
  printf("[proxy-ts] clearkey: %d chave(s) %s (kid %s); %s, audio %s\n", ck->n,
         ck->addon ? "do addon (behaviorHints)" : "na URL da fonte", kids, urlMpd ? "DASH" : "HLS fMP4",
         temAudio ? "em trilha a parte" : "junto do video");
  if (lv->chaveMetodo[0])
    printf("[proxy-ts] clearkey: EXT-X-KEY METHOD=%s KEYFORMAT=%s URI=%s:\n", lv->chaveMetodo,
           lv->chaveFormato[0] ? lv->chaveFormato : "-", lv->chaveEsquema[0] ? lv->chaveEsquema : "-");
  fflush(stdout);
  if (!cencts_disponivel()) {
    printf("[proxy-ts] clearkey: esta build nao tem o FFmpeg do conversor: fim (o app tenta a fonte direto)\n");
    fflush(stdout);
    return;
  }
  if (urlMpd) la = laDash;
  else if (temAudio && !(la = malloc(sizeof *la))) return;
  lista[0] = lv; lista[1] = la;
  while (pxViva(c)) {
    int novos = 0, novosAudio = 0;
    long kbVideo = 0;
    unsigned long msVideo = 0;
    if (urlMpd) {
      int ta = 0;
      if (!primeira && (!pxMpdListas(c, urlMpd, cabs, ncabs, lv, la, &ta, NULL, 0, motivo, sizeof motivo) ||
                        ta != temAudio)) {
        if (!pxViva(c)) break;
        if (++falhas >= PX_FALHAS_MAX) { printf("[proxy-ts] dash: MPD falhou %d vezes (%s): fim\n", falhas,
                                                ta != temAudio ? "a trilha de audio sumiu" : motivo); break; }
        pxDormir(c, 1000);
        continue;
      }
    } else if (!primeira && !pxPlaylist(urlLista, cabs, ncabs, lv, motivo, sizeof motivo, NULL, 0)) {
      if (++falhas >= PX_FALHAS_MAX) { printf("[proxy-ts] clearkey: playlist de video falhou %d vezes: fim\n", falhas); break; }
      pxDormir(c, 1000);
      continue;
    }
    if (temAudio && !urlMpd) {
      long n = 0;
      RedeMedida md;
      unsigned char *b = pxBaixarCancelavel(c, urlAudio, 8, cabs, ncabs, 1048576, &n, &md);
      int ok = b && n > 0 && md.status >= 200 && md.status < 300 && pxLer((char *)b, urlAudio, la) && !la->mestre;
      free(b);
      if (!pxViva(c)) break;
      if (!ok) {
        printf("[proxy-ts] clearkey: playlist de audio de %s falhou (HTTP %d)\n", pxHost(urlAudio, host, sizeof host), md.status);
        fflush(stdout);
        if (++falhas >= PX_FALHAS_MAX) break;
        pxDormir(c, 1000);
        continue;
      }
    }
    falhas = 0;
    primeira = 0;
    if (!ct) {
      // Comeca perto da ponta, como o pxHls; o init de cada trilha e o do
      // primeiro segmento que vai sair.
      unsigned char *init[2] = { NULL, NULL };
      long nInit[2] = { 0, 0 };
      int ok = 1;
      for (t = 0; t < 1 + temAudio; t++) {
        PxLista *l = lista[t];
        int i0 = l->n > PX_PONTA ? l->n - PX_PONTA : 0, m = l->segMapa[i0];
        RedeMedida md;
        ultimo[t] = (l->ids ? l->segId[i0] : (long long)l->seq0 + i0) - 1;
        if (m < 0) { printf("[proxy-ts] clearkey: trilha %d sem init (EXT-X-MAP / initialization): fim\n", t); ok = 0; break; }
        snprintf(mapa[t], sizeof mapa[0], "%s", l->mapa[m]);
        init[t] = pxBaixarCancelavel(c, mapa[t], 15, cabs, ncabs, 4L << 20, &nInit[t], &md);
        if (!init[t] || nInit[t] <= 8 || md.status < 200 || md.status >= 300) {
          printf("[proxy-ts] clearkey: init da trilha %d (%s) falhou (HTTP %d, %ld B): fim\n", t,
                 pxHost(mapa[t], host, sizeof host), md.status, nInit[t]);
          ok = 0; break;
        }
      }
      if (ok) {
        ct = cencts_abrir(init[0], (size_t)nInit[0], init[1], (size_t)nInit[1], ck, pxSaidaCenc, &saida,
                          motivo, sizeof motivo);
        if (!ct) printf("[proxy-ts] clearkey: o conversor nao abriu (%s): fim\n", motivo);
        else {
          cencts_descrever(ct, desc, sizeof desc);
          printf("[proxy-ts] clearkey: %s\n", desc);
        }
      }
      free(init[0]); free(init[1]);
      fflush(stdout);
      if (!ct) break;
    }
    // Um segmento novo de cada trilha por vez (video, depois audio), e nao
    // todo o video primeiro: com segmentos de 6 s a primeira rodada (3 de
    // cada) passava da janela de 10 s do mux mpegts e o TS levava o video ate
    // 8 s a frente do audio dele.
    int pos[2] = { 0, 0 }, pendente = 1;
    while (pendente && pxViva(c)) {
      pendente = 0;
      for (t = 0; t < 1 + temAudio && pxViva(c); t++) {
        PxLista *l = lista[t];
        long long seq = 0;
        int i;
        long n = 0;
        RedeMedida md;
        unsigned char *b;
        int r, m;
        unsigned long ms0;
        while (pos[t] < l->n && (l->ids ? l->segId[pos[t]] : (long long)l->seq0 + pos[t]) <= ultimo[t]) pos[t]++;
        if (pos[t] >= l->n) continue;
        i = pos[t]++;
        pendente = 1;
        seq = l->ids ? l->segId[i] : (long long)l->seq0 + i;
        m = l->segMapa[i];
        ultimo[t] = seq;
        // Init novo (EXT-X-MAP mudou: troca de periodo no DASH de origem).
        if (m >= 0 && strcmp(mapa[t], l->mapa[m])) {
          long ni = 0;
          unsigned char *ib = pxBaixarCancelavel(c, l->mapa[m], 15, cabs, ncabs, 4L << 20, &ni, &md);
          snprintf(mapa[t], sizeof mapa[0], "%s", l->mapa[m]);
          r = ib && ni > 8 ? cencts_trocar_init(ct, t, ib, (size_t)ni) : -1;
          free(ib);
          printf("[proxy-ts] clearkey: init novo na trilha %d: %s\n", t, r > 0 ? "ok" : "falhou");
          if (r > 0) { cencts_descrever(ct, desc, sizeof desc); printf("[proxy-ts] clearkey: %s\n", desc); }
          fflush(stdout);
        }
        if (t == 0) pxInicioSegmento(c->fluxo);
        b = pxBaixarCancelavel(c, l->uri[i], 15, cabs, ncabs, PX_SEG_TETO, &n, &md);
        ms0 = md.ms;
        if (!pxViva(c)) { free(b); break; }
        if (!b || n <= 8 || md.status < 200 || md.status >= 300) {
          printf("[proxy-ts] clearkey: segmento %lld da trilha %d (HTTP %d, %ld B): pulado\n", seq, t, md.status, n);
          fflush(stdout);
          free(b);
          continue;
        }
        r = cencts_segmento(ct, t, b, (size_t)n);
        free(b);
        if (r == -2) goto fim;   // o leitor saiu
        if (r < 0) { printf("[proxy-ts] clearkey: conversor parou (%s): fim\n", cencts_erro(ct)); fflush(stdout); goto fim; }
        if (!r && cencts_erro(ct)[0] && errosSeg++ < 5) {
          printf("[proxy-ts] clearkey: segmento %lld da trilha %d: %s\n", seq, t, cencts_erro(ct));
          fflush(stdout);
        }
        if (t == 0) { segs++; novos++; kbVideo += n / 1024; msVideo += ms0; desdeNovo = time(NULL); }
        else novosAudio++;
      }
    }
    // Uma linha por rodada (as 3 primeiras e depois a cada 30 segmentos): o
    // TS so sai depois do audio da mesma rodada (o mux intercala os dois).
    if (novos && (segs <= 3 || segs / 30 != (segs - novos) / 30)) {
      printf("[proxy-ts] clearkey: %ld segmento(s) de video (+%d: %ld KB em %lu ms), +%d de audio; TS %ld KB ate agora",
             segs, novos, kbVideo, msVideo, novosAudio, saida.bytes / 1024);
      if (cencts_cifrados(ct)) printf(", %ld pacote(s) ainda cifrado(s) (sem chave)", cencts_cifrados(ct));
      printf("\n");
      fflush(stdout);
    }
    if (lv->fim) { printf("[proxy-ts] clearkey: %s: fim\n", urlMpd ? "MPD estatico" : "playlist com ENDLIST"); break; }
    if (!novos && time(NULL) - desdeNovo > PX_SEM_NOVO_S) {
      printf("[proxy-ts] clearkey: %d s sem segmento novo: fim\n", PX_SEM_NOVO_S);
      break;
    }
    pxDormir(c, novos ? lv->alvo * 1000 : lv->alvo * 500);
  }
fim:
  if (ct) {
    printf("[proxy-ts] clearkey: fim: %ld segmento(s), %ld KB de TS em %ld s; cifrados=%ld fora_de_ordem=%ld%s%s\n",
           segs, saida.bytes / 1024, (long)(time(NULL) - t0), cencts_cifrados(ct), cencts_fora_de_ordem(ct),
           cencts_erro(ct)[0] ? " ultimo erro: " : "", cencts_erro(ct));
    cencts_fechar(ct);
  }
  fflush(stdout);
  if (!urlMpd) free(la);
  *segsOut = segs;
  *bytesOut = saida.bytes;
}

static void pxHls(PxConexao *c, const char *urlLista, const char *cabsAddon, const ClearKeys *ck) {
  PxLista *lp = malloc(sizeof *lp);
  PxChave *chaves = calloc(4, sizeof *chaves);
  PxTabelas tab;
  char base[NV_MEDIA_URL_MAX], cabs[FONTECAB_MAX], audio[NV_MEDIA_URL_MAX];
  long ultimo = -1, segs = 0, bytes = 0, decifrados = 0;
  int falhas = 0, nChaves = 0;
  time_t desdeNovo = time(NULL), t0 = time(NULL);
  memset(&tab, 0, sizeof tab);
  snprintf(cabs, sizeof cabs, "%s", cabsAddon ? cabsAddon : "");
  if (!lp || !chaves) { free(lp); free(chaves); return; }
#define l (*lp)
  while (pxViva(c)) {
    int i, novos = 0;
    if (!pxPlaylist(urlLista, cabs, sizeof cabs, &l, base, sizeof base, audio, sizeof audio)) {
      if (++falhas >= PX_FALHAS_MAX) { printf("[proxy-ts] playlist falhou %d vezes: fim\n", falhas); break; }
      pxDormir(c, 1000);
      continue;
    }
    falhas = 0;
    // ClearKey: fMP4 cifrado com as chaves na URL da fonte.
    if (l.fmp4 && ck && ck->n > 0) {
      pxHlsCenc(c, urlLista, cabs, sizeof cabs, lp, NULL, NULL, audio, ck, &segs, &bytes);
      break;
    }
    if (l.cifrado || l.fmp4) {
      printf("[proxy-ts] HLS %s: o proxy nao converte, fim (o app tenta a fonte direto)\n",
             l.cifrado ? "cifrado por metodo sem suporte (SAMPLE-AES ou outro)" : "fMP4 (EXT-X-MAP)");
      // O que a 05/12 nao dizia: qual cifra, e se a fonte trazia chaves.
      printf("[proxy-ts] EXT-X-KEY METHOD=%s KEYFORMAT=%s URI=%s: fMP4=%d, chaves na URL=%d\n",
             l.chaveMetodo[0] ? l.chaveMetodo : "-", l.chaveFormato[0] ? l.chaveFormato : "-",
             l.chaveEsquema[0] ? l.chaveEsquema : "-", l.fmp4, ck ? ck->n : 0);
      fflush(stdout);
      break;
    }
    // A PRIMEIRA LEITURA comeca perto da ponta; playlist que voltou atras
    // (painel reiniciou o canal) recomeca da ponta tambem.
    if (ultimo < 0 || l.seq0 + l.n - 1 < ultimo) {
      long ini = l.seq0 + (l.n > PX_PONTA ? l.n - PX_PONTA : 0);
      if (ultimo >= 0) printf("[proxy-ts] a playlist voltou (seq %ld < %ld): recomecando da ponta\n",
                              l.seq0 + l.n - 1, ultimo);
      else printf("[proxy-ts] HLS: %d segmento(s), alvo %d s, comecando no %ld\n", l.n, l.alvo,
                  ini - l.seq0);
      fflush(stdout);
      ultimo = ini - 1;
    }
    for (i = 0; i < l.n && pxViva(c); i++) {
      long seq = l.seq0 + i, n = 0, ini;
      RedeMedida md;
      unsigned char *b;
      if (seq <= ultimo) continue;
      pthread_mutex_lock(&trava); cancelarEmCurso = &c->cancelar; pthread_mutex_unlock(&trava);
      b = (unsigned char *)pxBaixarCab(l.uri[i], 15, cabs, sizeof cabs, PX_SEG_TETO, &c->cancelar, &n, &md);
      pthread_mutex_lock(&trava); if (cancelarEmCurso == &c->cancelar) cancelarEmCurso = NULL; pthread_mutex_unlock(&trava);
      if (!pxViva(c)) { free(b); break; }
      ultimo = seq;
      // AES-128: decifra no lugar (CBC), tira o PKCS#7 e segue como TS.
      if (b && n >= 16 && l.segChave[i] >= 0) {
        const unsigned char *k = pxChave(c, l.chave[(int)l.segChave[i]], cabs, sizeof cabs, chaves, &nChaves);
        unsigned char iv[16];
        Aes128 aes;
        if (!k) { free(b); printf("[proxy-ts] HLS AES-128 sem chave: fim (o app tenta a fonte direto)\n"); fflush(stdout); break; }
        if (l.segTemIv[i]) memcpy(iv, l.segIv[i], 16);
        else { memset(iv, 0, 16); for (int j = 0; j < 8; j++) iv[15 - j] = (unsigned char)((unsigned long long)seq >> (8 * j)); }
        aes128_chave(&aes, k);
        n -= n % 16;
        aes128_cbc_decifrar(&aes, iv, b, (size_t)n);
        n = (long)aes128_sem_pkcs7(b, (size_t)n);
        if (++decifrados == 1) {
          printf("[proxy-ts] HLS AES-128: primeiro segmento decifrado (%ld KB, %s)\n", n / 1024,
                 n > 0 && b[0] == 0x47 ? "abre com 0x47" : "nao abre com 0x47");
          fflush(stdout);
        }
      }
      if (!b || n < 188 || (ini = pxInicio(b, n)) < 0) {
        printf("[proxy-ts] segmento %ld sem TS (HTTP %d, %ld B): pulado\n", seq, md.status, n);
        fflush(stdout);
        free(b);
        continue;
      }
      // PAT/PMT ANTES DO PRIMEIRO PACOTE do segmento (o "203 AV Type Not
      // Founded" do segmento unico na C9): se o segmento nao abre com o PAT,
      // repoe o ultimo PAT/PMT visto antes dele.
      pxColher(b + ini, n - ini, &tab);
      pthread_mutex_lock(&c->fluxo->trava);
      c->fluxo->tabelas = tab;
      pthread_mutex_unlock(&c->fluxo->trava);
      pxInicioSegmento(c->fluxo);
      if (pxPid(b + ini) != 0 && tab.temPat && tab.temPmt) {
        if (!pxEntregar(c, tab.pat, 188) || !pxEntregar(c, tab.pmt, 188)) { free(b); goto fim; }
      }
      if (!pxEntregar(c, b + ini, (size_t)((n - ini) / 188 * 188))) { free(b); goto fim; }
      segs++; bytes += n - ini; novos++;
      if (segs <= 3 || segs % 30 == 0) {
        printf("[proxy-ts] segmento %ld: %ld KB em %lu ms (%s)\n", segs, (n - ini) / 1024, md.ms,
               pxPid(b + ini) == 0 ? "abre com PAT" : tab.temPat ? "PAT/PMT reposto" : "sem PAT");
        fflush(stdout);
      }
      free(b);
      desdeNovo = time(NULL);
    }
    if (l.fim) { printf("[proxy-ts] playlist com ENDLIST: fim\n"); break; }
    if (!novos && time(NULL) - desdeNovo > PX_SEM_NOVO_S) {
      printf("[proxy-ts] %d s sem segmento novo: fim\n", PX_SEM_NOVO_S);
      break;
    }
    // REFRESH: metade do alvo quando nada veio (o segmento seguinte esta para
    // sair), o alvo inteiro depois de entregar.
    pxDormir(c, (novos ? l.alvo * 1000 : l.alvo * 500));
  }
fim:
#undef l
  free(lp);
  free(chaves);
  printf("[proxy-ts] sessao %u encerrada: %ld segmento(s), %ld KB em %ld s\n", c->sessao, segs,
         bytes / 1024, (long)(time(NULL) - t0));
  fflush(stdout);
}

// --- DASH ao vivo com chaves (CNC Verse, 05/12) ------------------------------
// A versao nova do addon manda o .mpd do JioTV+ com as chaves em
// behaviorHints.clearKeys. mpd.c le o MPD e escolhe um video (a mesma regra
// de resolucao da variante HLS) e um audio; cada trilha vira uma PxLista
// (init em mapa[0], ids $Number$/$Time$) e o resto e o caminho do HLS fMP4:
// cenc_ts.c decifra e sai TS continuo.
static void pxTrilhaLista(const MpdTrilha *t, PxLista *l, int alvo, int fim) {
  memset(l, 0, sizeof *l);
  l->alvo = alvo; l->fim = fim; l->fmp4 = 1; l->ids = 1;
  l->n = t->n < PX_SEG_MAX ? t->n : PX_SEG_MAX;
  if (t->init[0]) { l->nMapas = 1; snprintf(l->mapa[0], sizeof l->mapa[0], "%s", t->init); }
  for (int i = 0; i < l->n; i++) {
    snprintf(l->uri[i], sizeof l->uri[i], "%s", t->uri[i]);
    l->segId[i] = t->id[i];
    l->segMapa[i] = t->init[0] ? 0 : -1;
  }
}

static int pxMpdListas(PxConexao *c, const char *url, char *cabs, size_t ncabs, PxLista *lv, PxLista *la,
                       int *temAudio, char *desc, size_t nd, char *erro, size_t ne) {
  long n = 0;
  RedeMedida md;
  struct timespec ts;
  Mpd *m = malloc(sizeof *m);
  unsigned char *b;
  int ok;
  *temAudio = 0;
  if (!m) { snprintf(erro, ne, "sem memoria"); return 0; }
  b = pxBaixarCancelavel(c, url, 10, cabs, ncabs, 4L << 20, &n, &md);
  if (!b || n <= 0 || md.status < 200 || md.status >= 300) {
    snprintf(erro, ne, "MPD HTTP %d, %ld B", md.status, n);
    free(b); free(m);
    return 0;
  }
  clock_gettime(CLOCK_REALTIME, &ts);
  ok = mpd_ler((const char *)b, (size_t)n, url, nv_res_opcao_altura(ajustes_livetv_resolucao()),
               (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000, m);
  free(b);
  if (!ok) { snprintf(erro, ne, "%s", m->erro); free(m); return 0; }
  pxTrilhaLista(&m->video, lv, m->alvo, !m->dinamico);
  if (m->temAudio && la) { pxTrilhaLista(&m->audio, la, m->alvo, !m->dinamico); *temAudio = 1; }
  if (desc && nd) {
    mpd_descrever(m, desc, nd);
    if (m->erro[0] && strlen(desc) + 4 < nd) snprintf(desc + strlen(desc), nd - strlen(desc), " (%s)", m->erro);
  }
  free(m);
  return 1;
}

static void pxDash(PxConexao *c, const char *urlMpd, const char *cabsAddon, const ClearKeys *ck) {
  PxLista *lv = malloc(sizeof *lv), *la = malloc(sizeof *la);
  char cabs[FONTECAB_MAX], desc[400], erro[160];
  long segs = 0, bytes = 0;
  int temAudio = 0;
  time_t t0 = time(NULL);
  snprintf(cabs, sizeof cabs, "%s", cabsAddon ? cabsAddon : "");
  if (lv && la) {
    if (!pxMpdListas(c, urlMpd, cabs, sizeof cabs, lv, la, &temAudio, desc, sizeof desc, erro, sizeof erro)) {
      printf("[proxy-ts] dash: %s: fim (o app tenta a fonte direto)\n", erro);
    } else {
      printf("[proxy-ts] dash: %s\n", desc);
      fflush(stdout);
      pxHlsCenc(c, urlMpd, cabs, sizeof cabs, lv, temAudio ? la : NULL, urlMpd, NULL, ck, &segs, &bytes);
    }
  }
  free(lv); free(la);
  printf("[proxy-ts] sessao %u encerrada: %ld segmento(s), %ld KB em %ld s\n", c->sessao, segs,
         bytes / 1024, (long)(time(NULL) - t0));
  fflush(stdout);
}

// O comeco da resposta e um MPD? (o XML pode trazer declaracao e comentario antes)
static int pxEhMpd(const char *b, long n) {
  long lim = n < 4096 ? n : 4096;
  for (long i = 0; i < lim; i++) {
    const char *q = b + i + 1;
    long r = lim - i - 1;
    if (b[i] != '<') continue;
    if (r >= 3 && !memcmp(q, "MPD", 3)) return 1;
    for (long k = 0; k < 8 && k < r; k++) {           // <mpd:MPD
      if (q[k] == ':') { if (r - k - 1 >= 3 && !memcmp(q + k + 1, "MPD", 3)) return 1; break; }
      if (!isalnum((unsigned char)q[k])) break;
    }
  }
  return 0;
}

static void *pxProduzir(void *u) {
  PxFluxo *f = u;
  if (f->dash) pxDash(&f->produtor, f->lista, f->cabs, &f->ck);
  else pxHls(&f->produtor, f->lista, f->cabs, &f->ck);
  pthread_mutex_lock(&f->trava);
  f->encerrado = 1; pthread_cond_broadcast(&f->chegou);
  pthread_mutex_unlock(&f->trava);
  pxFluxoSoltar(f);
  return NULL;
}

static PxFluxo *pxFluxoPegar(PxConexao *c, const char *lista, const char *cabs, int dash) {
  PxFluxo *f;
  pthread_t t;
  pthread_mutex_lock(&trava);
  if (!pxViva(c)) { pthread_mutex_unlock(&trava); return NULL; }
  f = fluxoAtual;
  if (f) {
    int encerrado;
    pthread_mutex_lock(&f->trava); encerrado = f->encerrado; pthread_mutex_unlock(&f->trava);
    if (encerrado) { pxFluxoParar(); f = NULL; }
  }
  if (!f && lista) {
    f = calloc(1, sizeof *f);
    if (f) f->buffer = malloc(PX_BUFFER);
    if (!f || !f->buffer) { if (f) free(f); pthread_mutex_unlock(&trava); return NULL; }
    if (pthread_mutex_init(&f->trava, NULL) != 0) {
      free(f->buffer); free(f); pthread_mutex_unlock(&trava); return NULL;
    }
    if (pthread_cond_init(&f->chegou, NULL) != 0) {
      pthread_mutex_destroy(&f->trava); free(f->buffer); free(f);
      pthread_mutex_unlock(&trava); return NULL;
    }
    f->refs = 2; // sessao e produtor
    f->produtor.s = -1; f->produtor.sessao = c->sessao; f->produtor.fluxo = f;
    snprintf(f->lista, sizeof f->lista, "%s", lista);
    snprintf(f->cabs, sizeof f->cabs, "%s", cabs ? cabs : "");
    // As chaves vem na URL da fonte (a final, depois de redirecionar, pode
    // nao trazer a query, entao a original vale tambem) ou do addon
    // (behaviorHints.clearKeys, guardadas pela URL original da fonte).
    if (!clearkey_da_url(lista, &f->ck)) clearkey_da_fonte(c->fonte, &f->ck);
    f->dash = dash;
    fluxoAtual = f;
    if (pthread_create(&t, NULL, pxProduzir, f) != 0) {
      fluxoAtual = NULL; pxFluxoDestruir(f); pthread_mutex_unlock(&trava); return NULL;
    }
    pthread_detach(t);
  }
  if (f) {
    f->refs++;
    pthread_mutex_lock(&f->trava);
    f->leitores++; f->semLeitorDesde = 0;
    c->pos = pxCursorInicio(f); c->proteger = 1;
    c->proxima = f->clientes; f->clientes = c;
    pthread_mutex_unlock(&f->trava);
  }
  pthread_mutex_unlock(&trava);
  return f;
}

static uint64_t pxCursorInicio(const PxFluxo *f) {
  uint64_t ini = f->fim;
  unsigned n = f->nSegmentos < 64 ? f->nSegmentos : 64;
  for (unsigned i = 0; i < n; i++)
    if (f->segmentos[i] >= f->inicio && f->segmentos[i] < ini) ini = f->segmentos[i];
  // Um segmento pode exceder o buffer. Ainda ha TS alinhado disponivel;
  // o leitor repoe PAT/PMT e o decoder reencontra o proximo quadro chave.
  return ini == f->fim ? f->inicio : ini;
}

static void pxServirFluxo(PxConexao *c) {
  const char cab[] = "HTTP/1.1 200 OK\r\nContent-Type: video/mp2t\r\n"
    "Cache-Control: no-cache\r\nConnection: close\r\n\r\n";
  PxFluxo *f = c->fluxo;
  unsigned char *b = malloc(PX_BLOCO);
  uint64_t pos;
  int reporTabelas = 1;
  if (c->s < 0) { free(b); return; }
  if (!b || !pxEnviar(c->s, cab, sizeof cab - 1)) { free(b); return; }
  pthread_mutex_lock(&f->trava); pos = c->pos; pthread_mutex_unlock(&f->trava);
  while (pxViva(c)) {
    size_t n, off, primeira;
    PxTabelas tab = {0};
    pthread_mutex_lock(&f->trava);
    if (pos >= f->fim && !f->encerrado) {
      struct timespec ts;
      clock_gettime(CLOCK_REALTIME, &ts); ts.tv_sec++;
      pthread_cond_timedwait(&f->chegou, &f->trava, &ts);
    }
    if (pos < f->inicio) { pos = pxCursorInicio(f); reporTabelas = 1; }
    if (pos >= f->fim) {
      int fim = f->encerrado;
      unsigned char byte;
      ssize_t r;
      pthread_mutex_unlock(&f->trava);
      if (fim) break;
      // Detecta a sonda fechada mesmo sem segmento novo, sem conservar um
      // leitor fantasma e a ingestao apos o uMS sair.
      r = recv(c->s, &byte, 1, MSG_PEEK | MSG_DONTWAIT);
      if (r == 0 || (r < 0 && errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK)) break;
      continue;
    }
    n = f->fim - pos > PX_BLOCO ? PX_BLOCO : (size_t)(f->fim - pos);
    off = (size_t)(pos % PX_BUFFER);
    primeira = n < PX_BUFFER - off ? n : PX_BUFFER - off;
    memcpy(b, f->buffer + off, primeira);
    memcpy(b + primeira, f->buffer, n - primeira);
    if (reporTabelas) { tab = f->tabelas; reporTabelas = 0; }
    pos += n;
    pthread_mutex_unlock(&f->trava);
    if (tab.temPat && tab.temPmt &&
        (!pxEnviar(c->s, tab.pat, 188) || !pxEnviar(c->s, tab.pmt, 188))) break;
    if (!pxEnviar(c->s, b, n)) break;
    pthread_mutex_lock(&f->trava);
    c->pos = pos; c->proteger = 1;
    pthread_cond_broadcast(&f->chegou);
    pthread_mutex_unlock(&f->trava);
  }
  free(b);
}

// --- RELAY (CNC Verse, 04/12) ------------------------------------------------
// O player da Samsung so manda User-Agent e Cookie; o da LG, Referer,
// User-Agent e Cookie. Fonte de addon que exige outro cabecalho (Origin, ...)
// toca pelo relay: o player pede http://127.0.0.1:P/r/<id>/<url em base64>/<nome>
// e o relay busca a fonte com TODOS os cabecalhos do addon, Range repassado.
// Playlist HLS volta reescrita: variantes, segmentos, EXT-X-KEY e EXT-X-MAP
// apontam de novo para o relay. O player continua decifrando, buscando e
// trocando de qualidade sozinho; so a rede passa pelo app. Sem estado alem dos
// cabecalhos de cada id (as 4 ultimas aberturas).
#define PX_RELAY_IDS 4
#define PX_RELAY_LISTA_TETO (4L << 20)
static struct { unsigned id; char cabs[FONTECAB_MAX]; } relays[PX_RELAY_IDS];
static unsigned relayUltimo, relaySal;
static char relayPendentes[FONTECAB_MAX];

static const char pxB64c[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
static int pxB64(const char *s, char *d, size_t n) {
  size_t k = strlen(s), o = 0;
  for (size_t i = 0; i < k; i += 3) {
    unsigned v = (unsigned char)s[i] << 16 | (i + 1 < k ? (unsigned char)s[i + 1] << 8 : 0) |
                 (i + 2 < k ? (unsigned char)s[i + 2] : 0);
    int m = i + 2 < k ? 4 : i + 1 < k ? 3 : 2;
    if (o + (size_t)m + 1 > n) return 0;
    for (int j = 0; j < m; j++) d[o++] = pxB64c[(v >> (18 - 6 * j)) & 63];
  }
  d[o] = 0;
  return 1;
}
static int pxDeB64(const char *s, size_t k, char *d, size_t n) {
  size_t o = 0;
  unsigned v = 0;
  int bits = 0;
  for (size_t i = 0; i < k; i++) {
    const char *p = memchr(pxB64c, s[i], 64);
    if (!p) return 0;
    v = v << 6 | (unsigned)(p - pxB64c); bits += 6;
    if (bits >= 8) {
      bits -= 8;
      if (o + 1 >= n) return 0;
      d[o++] = (char)((v >> bits) & 0xFF);
    }
  }
  d[o] = 0;
  return o > 0;
}

// O nome no fim do caminho local: o do arquivo de origem (o player olha a
// extensao), so com caracteres seguros; playlist sempre termina em .m3u8.
static void pxRelayNome(const char *url, int lista, char *d, size_t n) {
  const char *q = url + strcspn(url, "?#"), *b = q;
  size_t o = 0;
  while (b > url && b[-1] != '/') b--;
  if (b > url + 8 && b < q) {
    for (const char *p = b; p < q && o + 6 < n && o < 64; p++) {
      char c = *p;
      d[o++] = (char)((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                      c == '.' || c == '-' || c == '_' ? c : '_');
    }
  }
  if (!o) d[o++] = lista ? 'm' : 's';
  d[o] = 0;
  if (lista && (o < 5 || strcmp(d + o - 5, ".m3u8"))) snprintf(d + o, n - o, ".m3u8");
}

static int pxRelayUrl(unsigned id, const char *abs, int lista, char *d, size_t n) {
  char b64[NV_MEDIA_URL_MAX * 2], nome[80];
  if (!pxB64(abs, b64, sizeof b64)) return 0;
  pxRelayNome(abs, lista, nome, sizeof nome);
  return snprintf(d, n, "http://127.0.0.1:%d/r/%u/%s/%s", porta, id, b64, nome) < (int)n;
}

typedef struct { char *p; size_t n, cap; int erro; } PxTexto;
static void pxPor(PxTexto *t, const char *s, size_t k) {
  if (t->erro) return;
  if (t->n + k + 1 > t->cap) {
    size_t cap = (t->n + k + 1) * 2;
    char *p = realloc(t->p, cap);
    if (!p) { t->erro = 1; return; }
    t->p = p; t->cap = cap;
  }
  memcpy(t->p + t->n, s, k); t->n += k; t->p[t->n] = 0;
}

// Reescreve a playlist `txt` (base = endereco final dela) para o relay `id`.
static char *pxRelayReescrever(unsigned id, const char *txt, size_t tam, const char *base, size_t *saida) {
  PxTexto o = {0};
  const char *p = txt, *fim = txt + tam;
  int variante = 0;
  char *abs = malloc(NV_MEDIA_URL_MAX), *loc = malloc(NV_MEDIA_URL_MAX * 2 + 256), *linha = malloc(8192);
  if (!abs || !loc || !linha) { free(abs); free(loc); free(linha); return NULL; }
  while (p < fim) {
    size_t k = 0;
    const char *e = p;
    while (e < fim && *e != '\n' && *e != '\r') e++;
    k = (size_t)(e - p);
    if (k >= 8192) k = 8191;
    memcpy(linha, p, k); linha[k] = 0;
    if (linha[0] && linha[0] != '#') {
      pxJuntar(base, linha, abs, NV_MEDIA_URL_MAX);
      if (pxRelayUrl(id, abs, variante || !strcmp(fontecab_tipo(abs), "m3u8"), loc, NV_MEDIA_URL_MAX * 2 + 256))
        pxPor(&o, loc, strlen(loc));
      else pxPor(&o, abs, strlen(abs));
      variante = 0;
    } else {
      char *u = linha[0] == '#' ? strstr(linha, "URI=\"") : NULL;
      if (!strncmp(linha, "#EXT-X-STREAM-INF", 17)) variante = 1;
      if (u && strncmp(u + 5, "skd:", 4) && strncmp(u + 5, "data:", 5)) {
        char *f = strchr(u + 5, '"');
        int lista = !strncmp(linha, "#EXT-X-MEDIA", 12) || !strncmp(linha, "#EXT-X-I-FRAME-STREAM-INF", 25);
        if (f) {
          char rel[4096];
          snprintf(rel, sizeof rel, "%.*s", (int)(f - (u + 5)), u + 5);
          pxJuntar(base, rel, abs, NV_MEDIA_URL_MAX);
          pxPor(&o, linha, (size_t)(u + 5 - linha));
          if (pxRelayUrl(id, abs, lista, loc, NV_MEDIA_URL_MAX * 2 + 256)) pxPor(&o, loc, strlen(loc));
          else pxPor(&o, abs, strlen(abs));
          pxPor(&o, f, strlen(f));
        } else pxPor(&o, linha, strlen(linha));
      } else pxPor(&o, linha, strlen(linha));
    }
    pxPor(&o, "\n", 1);
    p = e;
    if (p < fim && *p == '\r') p++;
    if (p < fim && *p == '\n') p++;
  }
  free(abs); free(loc); free(linha);
  if (o.erro) { free(o.p); return NULL; }
  *saida = o.n;
  return o.p;
}

static const char *pxRelayTipo(const char *nome) {
  const char *t = fontecab_tipo(nome);
  if (!strcmp(t, "ts")) return "video/mp2t";
  if (!strcmp(t, "mp4")) return "video/mp4";
  if (!strcmp(t, "mkv")) return "video/x-matroska";
  if (strstr(nome, ".m4s") || strstr(nome, ".m4v") || strstr(nome, ".mp4")) return "video/mp4";
  if (strstr(nome, ".aac")) return "audio/aac";
  return "application/octet-stream";
}

typedef struct {
  int s, decidido, lista, enviouCabecalho, range;
  int64_t ini, fim, enviados, total;
  const char *tipo;
  PxTexto corpo;
} PxRelay;

static int pxRelayCabecalho(PxRelay *r) {
  char h[512];
  int64_t total = __atomic_load_n(&r->total, __ATOMIC_RELAXED);
  if (r->range && total > 0) {
    int64_t ate = r->fim >= 0 && r->fim < total ? r->fim : total - 1;
    snprintf(h, sizeof h, "HTTP/1.1 206 Partial Content\r\nContent-Type: %s\r\nAccept-Ranges: bytes\r\n"
             "Content-Range: bytes %lld-%lld/%lld\r\nContent-Length: %lld\r\nConnection: close\r\n\r\n",
             r->tipo, (long long)r->ini, (long long)ate, (long long)total, (long long)(ate - r->ini + 1));
  } else if (total > 0 && !r->ini)
    snprintf(h, sizeof h, "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nAccept-Ranges: bytes\r\n"
             "Content-Length: %lld\r\nConnection: close\r\n\r\n", r->tipo, (long long)total);
  else
    snprintf(h, sizeof h, "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nConnection: close\r\n\r\n", r->tipo);
  r->enviouCabecalho = 1;
  return pxEnviar(r->s, h, strlen(h));
}

static int pxRelayPassar(PxRelay *r, const char *d, size_t n) {
  if (r->fim >= 0) {
    int64_t falta = r->fim - r->ini + 1 - r->enviados;
    if (falta <= 0) return 0;
    if ((int64_t)n > falta) n = (size_t)falta;
  }
  if (!pxEnviar(r->s, d, n)) return 0;
  r->enviados += (int64_t)n;
  return r->fim < 0 || r->enviados < r->fim - r->ini + 1;
}

static int pxRelaySink(void *u, const char *d, size_t n) {
  PxRelay *r = u;
  if (!r->decidido) {
    pxPor(&r->corpo, d, n);
    if (r->corpo.erro) return 0;
    if (r->corpo.n < 7) return 1;
    r->decidido = 1;
    r->lista = !r->ini && !memcmp(r->corpo.p, "#EXTM3U", 7);
    if (r->lista) return 1;
    if (!pxRelayCabecalho(r)) return 0;
    { int seguir = pxRelayPassar(r, r->corpo.p, r->corpo.n);
      r->corpo.n = 0;
      return seguir; }
  }
  if (r->lista) {
    pxPor(&r->corpo, d, n);
    return !r->corpo.erro && (long)r->corpo.n <= PX_RELAY_LISTA_TETO;
  }
  return pxRelayPassar(r, d, n);
}

static void pxRelayAtender(PxConexao *c, const char *req) {
  char cabs[FONTECAB_MAX], fonte[NV_MEDIA_URL_MAX], final[8192], h[256];
  const char *p = req + 7, *b, *n;
  unsigned id = (unsigned)strtoul(p, (char **)&b, 10);
  int slot = -1, volta, ret = -1, st = 0;
  PxRelay r;
  memset(&r, 0, sizeof r);
  r.s = c->s; r.fim = -1; r.total = -1;
  if (*b == '/') b++;
  n = strchr(b, '/');
  pthread_mutex_lock(&trava);
  for (int i = 0; i < PX_RELAY_IDS; i++) if (relays[i].id && relays[i].id == id) slot = i;
  if (slot >= 0) snprintf(cabs, sizeof cabs, "%s", relays[slot].cabs);
  pthread_mutex_unlock(&trava);
  if (slot < 0 || !n || !pxDeB64(b, (size_t)(n - b), fonte, sizeof fonte) ||
      (strncmp(fonte, "http://", 7) && strncmp(fonte, "https://", 8))) {
    static const char nao[] = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
    pxEnviar(c->s, nao, sizeof nao - 1);
    printf("[relay] pedido recusado (id %u %s)\n", id, slot < 0 ? "antigo" : "invalido");
    fflush(stdout);
    return;
  }
  { char nome[96];
    size_t k = strcspn(n + 1, " ?\r\n");
    snprintf(nome, sizeof nome, "%.*s", (int)(k < 95 ? k : 95), n + 1);
    r.tipo = pxRelayTipo(nome); }
  for (const char *q = req; (q = strchr(q, '\n')) != NULL; ) {
    q++;
    if (!strncasecmp(q, "Range:", 6)) {
      long long a = 0, z = -1;
      const char *v = q + 6;
      while (*v == ' ') v++;
      if (!strncmp(v, "bytes=", 6) && sscanf(v + 6, "%lld-%lld", &a, &z) >= 1 && a >= 0) {
        r.range = 1; r.ini = a; r.fim = z >= a ? z : -1;
      }
      break;
    }
  }
  { struct timeval tv = { 120, 0 };
    setsockopt(c->s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv); }
  for (volta = 0; volta < 2; volta++) {
    int64_t bytes = 0;
    int cruz = 0;
    final[0] = 0;
    ret = rede_fluxo64(fonte, cabs, r.ini, pxRelaySink, &r, &r.total, &st, NULL, final, &cruz, 20000, &bytes);
    if (ret < 0 && !r.enviouCabecalho && !r.decidido && (st == 403 || st == 428) && !volta &&
        fontecab_usar_reserva(cabs, sizeof cabs)) {
      pthread_mutex_lock(&trava);
      if (relays[slot].id == id) snprintf(relays[slot].cabs, sizeof relays[slot].cabs, "%s", cabs);
      pthread_mutex_unlock(&trava);
      printf("[relay] HTTP %d com o User-Agent padrao: repetindo com %s\n", st, FONTECAB_UA_RESERVA);
      fflush(stdout);
      continue;
    }
    break;
  }
  // Corpo menor que 7 bytes, ou que acabou antes de decidir.
  if (!r.decidido && r.corpo.n && ret >= 0) {
    r.decidido = 1;
    if (pxRelayCabecalho(&r)) pxRelayPassar(&r, r.corpo.p, r.corpo.n);
  } else if (r.lista && ret >= 0) {
    size_t tam = 0;
    char *nova = pxRelayReescrever(id, r.corpo.p, r.corpo.n, final[0] ? final : fonte, &tam);
    if (nova) {
      snprintf(h, sizeof h, "HTTP/1.1 200 OK\r\nContent-Type: application/vnd.apple.mpegurl\r\n"
               "Content-Length: %lu\r\nCache-Control: no-cache\r\nConnection: close\r\n\r\n", (unsigned long)tam);
      if (pxEnviar(c->s, h, strlen(h))) pxEnviar(c->s, nova, tam);
      free(nova);
    } else ret = -1;
  }
  if (!r.enviouCabecalho && !(r.lista && ret >= 0)) {
    int cod = st >= 400 && st < 600 ? st : 502;
    snprintf(h, sizeof h, "HTTP/1.1 %d Relay\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", cod);
    pxEnviar(c->s, h, strlen(h));
  }
  // Seis linhas por id (playlist, chave, primeiros arquivos) e toda falha.
  { static unsigned ultimoId, contados;
    int chave = !strcmp(r.tipo, "application/octet-stream") && r.total >= 0 && r.total <= 64;
    if (ultimoId != id) { ultimoId = id; contados = 0; }
    // Playlist ao vivo: o player a pede a cada poucos segundos; 6 linhas por id.
    if (ret < 0 || contados++ < 6) {
      const char *hh = strstr(fonte, "://");
      hh = hh ? hh + 3 : fonte;
      printf("[relay] %u: %s %.*s HTTP %d%s%s\n", id, r.lista ? "playlist" : chave ? "chave" : "arquivo",
             (int)strcspn(hh, "/?#:@"), hh, st, r.range ? " (Range)" : "", ret < 0 ? " FALHOU" : "");
      fflush(stdout);
    } }
  free(r.corpo.p);
}

static void *pxAtender(void *u) {
  PxConexao *c = u;
  char req[16384], cab[512], cabs[FONTECAB_MAX];
  ssize_t r, tot = 0;
  unsigned s = 0;
  const char *q;
  // O PEDIDO: so a primeira linha interessa (GET /live.ts?s=N).
  while (tot < (ssize_t)sizeof req - 1) {
    r = recv(c->s, req + tot, sizeof req - 1 - (size_t)tot, 0);
    if (r <= 0) break;
    tot += r; req[tot] = 0;
    if (strstr(req, "\r\n\r\n") || strstr(req, "\n\n")) break;
  }
  req[tot > 0 ? tot : 0] = 0;
  if (!strncmp(req, "GET /r/", 7)) { pxRelayAtender(c, req); goto sair; }
  q = strstr(req, "?s=");
  if (q) s = (unsigned)strtoul(q + 3, NULL, 10);
  pthread_mutex_lock(&trava);
  if (s && s == atomic_load(&sessaoAtual)) snprintf(c->fonte, sizeof c->fonte, "%s", fonteAtual);
  else c->fonte[0] = 0;
  snprintf(cabs, sizeof cabs, "%s", c->fonte[0] ? cabsAtual : "");
  pthread_mutex_unlock(&trava);
  c->sessao = s;
  if (!c->fonte[0] || strncmp(req, "GET ", 4)) {
    static const char nao[] = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
    pxEnviar(c->s, nao, sizeof nao - 1);
    goto sair;
  }
  { const char *p = req, *range = "absent";
    while ((p = strchr(p, '\n')) != NULL) {
      p++;
      if (!strncasecmp(p, "Range:", 6)) {
        const char *v = p + 6;
        while (*v == ' ' || *v == '\t') v++;
        range = !strncmp(v, "bytes=0-", 8) ? "inicio" : "outro";
        break;
      }
    }
    // A URI e os demais cabecalhos podem conter credenciais. Somente a
    // categoria do Range ajuda a confirmar as sondas do uMS no aparelho.
    printf("[proxy-ts] sessao %u: GET (Range %s)\n", c->sessao, range);
    fflush(stdout); }
  // Uma conexao da mesma sessao usa a ingestao que ja esta em andamento.
  c->fluxo = pxFluxoPegar(c, NULL, NULL, 0);
  if (c->fluxo) {
    printf("[proxy-ts] sessao %u: GET compartilha a ingestao HLS\n", c->sessao);
    fflush(stdout); pxServirFluxo(c); goto sair;
  }
  // O QUE A FONTE E: um trecho do comeco decide entre TS continuo e playlist.
  { long n = 0;
    int st = 0, er = 0;
    char fin[NV_MEDIA_URL_MAX];
    char *b;
    fin[0] = 0;
    if (cabs[0]) {
      // Com os cabecalhos do addon (#283): sem eles o CDN recusa, e a sonda
      // concluiria "nao e playlist" e mandaria o uMS direto — que e o caminho
      // que nao toca. O endereco final sai de um pedido a parte, de 64 bytes.
      char copia[FONTECAB_MAX];
      const char *v[12];
      RedeMedida md;
      b = pxBaixarCab(c->fonte, 8, cabs, sizeof cabs, 65536, NULL, &n, &md);
      st = md.status;
      if (b && n >= 7 && (!strncmp(b, "#EXTM3U", 7) || pxEhMpd(b, n)) && st >= 200 && st < 300) {
        snprintf(copia, sizeof copia, "%s", cabs);
        if (!rede_url_final_cab(c->fonte, 8, pxVetor(copia, v), fin, sizeof fin, NULL)) fin[0] = 0;
      }
    } else
      b = rede_baixar_trecho_st(c->fonte, 8, 0, 65535, &n, &st, &er, fin, sizeof fin);
    ClearKeys ckMpd;
    int mpd = b && n > 0 && pxEhMpd(b, n) && (!st || (st >= 200 && st < 300));
    if (b && n >= 7 && !strncmp(b, "#EXTM3U", 7) && (!st || (st >= 200 && st < 300))) {
      free(b);
      c->fluxo = pxFluxoPegar(c, fin[0] ? fin : c->fonte, cabs, 0);
      if (c->fluxo) {
        printf("[proxy-ts] sessao %u: a fonte e playlist HLS; entregando TS continuo\n", c->sessao);
        fflush(stdout); pxServirFluxo(c);
      }
    } else if (mpd && clearkey_da_fonte(c->fonte, &ckMpd)) {
      // DASH cifrado com as chaves do addon: o player da TV nao toca isso.
      free(b);
      c->fluxo = pxFluxoPegar(c, fin[0] ? fin : c->fonte, cabs, 1);
      if (c->fluxo) {
        printf("[proxy-ts] sessao %u: a fonte e MPD (DASH) com chaves; entregando TS continuo\n", c->sessao);
        fflush(stdout); pxServirFluxo(c);
      }
    } else {
      // TS CONTINUO (ou qualquer outra coisa): o player vai direto a fonte,
      // como antes do proxy. O 302 nao custa nada ao caminho que ja tocava.
      int ts = b && n > 376 && pxInicio((unsigned char *)b, n) >= 0;
      free(b);
      printf("[proxy-ts] sessao %u: a fonte %s (HTTP %d, %ld B): redirecionando o player\n",
             c->sessao, ts ? "ja e TS continuo" : mpd ? "e MPD sem chaves" : "nao e playlist", st, n);
      atomic_store(&sessaoRedirecionada, c->sessao);
      fflush(stdout);
      snprintf(cab, sizeof cab, "HTTP/1.1 302 Found\r\nLocation: %s\r\nContent-Length: 0\r\n"
               "Connection: close\r\n\r\n", c->fonte);
      pxEnviar(c->s, cab, strlen(cab));
    }
  }
sair:
  if (c->fluxo) {
    PxConexao **p;
    pthread_mutex_lock(&c->fluxo->trava);
    for (p = &c->fluxo->clientes; *p && *p != c; p = &(*p)->proxima) {}
    if (*p) *p = c->proxima;
    if (--c->fluxo->leitores == 0) c->fluxo->semLeitorDesde = time(NULL);
    pthread_cond_broadcast(&c->fluxo->chegou);
    pthread_mutex_unlock(&c->fluxo->trava);
    pxFluxoSoltar(c->fluxo);
  }
  close(c->s);
  free(c);
  return NULL;
}

static void *pxOuvir(void *u) {
  (void)u;
  for (;;) {
    int s = accept(sockOuvir, NULL, NULL);
    PxConexao *c;
    pthread_t t;
    if (s < 0) { if (errno == EINTR) continue; usleep(200 * 1000); continue; }
#ifdef SO_NOSIGPIPE
    { int um = 1; setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &um, sizeof um); }
#endif
    { struct timeval tv = { 10, 0 };
      setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
      setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv); }
    c = calloc(1, sizeof *c);
    if (!c) { close(s); continue; }
    c->s = s;
    if (pthread_create(&t, NULL, pxAtender, c) == 0) pthread_detach(t);
    else { close(s); free(c); }
  }
  return NULL;
}

static int pxSubir(void) {
  struct sockaddr_in a;
  socklen_t al = sizeof a;
  pthread_t t;
  int um = 1;
  if (sockOuvir >= 0) return 1;
  signal(SIGPIPE, SIG_IGN);
  sockOuvir = socket(AF_INET, SOCK_STREAM, 0);
  if (sockOuvir < 0) return 0;
  setsockopt(sockOuvir, SOL_SOCKET, SO_REUSEADDR, &um, sizeof um);
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  a.sin_port = 0;   // porta livre
  if (bind(sockOuvir, (struct sockaddr *)&a, sizeof a) < 0 || listen(sockOuvir, 32) < 0 ||
      getsockname(sockOuvir, (struct sockaddr *)&a, &al) < 0) {
    close(sockOuvir); sockOuvir = -1; return 0;
  }
  porta = ntohs(a.sin_port);
  if (pthread_create(&t, NULL, pxOuvir, NULL) != 0) { close(sockOuvir); sockOuvir = -1; return 0; }
  pthread_detach(t);
  printf("[proxy-ts] ouvindo em 127.0.0.1:%d\n", porta);
  fflush(stdout);
  return 1;
}

int proxyts_disponivel(void) { return 1; }

void proxyts_definir_cabecalhos(const char *cabs) {
  pthread_mutex_lock(&trava);
  snprintf(cabsPendentes, sizeof cabsPendentes, "%s", cabs ? cabs : "");
  pthread_mutex_unlock(&trava);
}

void proxyts_relay_cabecalhos(const char *cabs) {
  pthread_mutex_lock(&trava);
  snprintf(relayPendentes, sizeof relayPendentes, "%s", cabs ? cabs : "");
  pthread_mutex_unlock(&trava);
}

// "nvrelay:<url>" -> http://127.0.0.1:P/r/<id>/... com os cabecalhos pendentes.
static int pxRelayAbrir(const char *fonte, char *saida, size_t n) {
  unsigned id;
  int ok;
  pthread_mutex_lock(&trava);
  if (!pxSubir()) { pthread_mutex_unlock(&trava); return 0; }
  // Id nao adivinhavel (revisao 04/12): o relay busca QUALQUER URL com os
  // cabecalhos do addon, entao outro app da TV nao pode acertar um id vivo.
  // Os 2 bits baixos seguem a vaga (id % PX_RELAY_IDS), o resto e sorteado.
  if (!relaySal) {
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f || fread(&relaySal, sizeof relaySal, 1, f) != 1) relaySal = 0;
    if (f) fclose(f);
    relaySal ^= (unsigned)time(NULL) ^ (unsigned)getpid() << 16 ^ (unsigned)(uintptr_t)&id;
    relaySal |= 1u;
  }
  relaySal ^= relaySal << 13; relaySal ^= relaySal >> 17; relaySal ^= relaySal << 5;
  relayUltimo++;
  id = (relaySal & ~(unsigned)(PX_RELAY_IDS - 1)) | (relayUltimo % PX_RELAY_IDS);
  if (!id) id = PX_RELAY_IDS;
  relays[id % PX_RELAY_IDS].id = id;
  // X-Nuvio-* sao recados do app ao player, nunca vao a origem.
  { char *d = relays[id % PX_RELAY_IDS].cabs;
    size_t u = 0;
    const char *p = relayPendentes;
    while (*p) {
      size_t k = strcspn(p, "\n");
      if (k && strncasecmp(p, "X-Nuvio-", 8) && u + k + 2 < sizeof relays[0].cabs) {
        if (u) d[u++] = '\n';
        memcpy(d + u, p, k); u += k;
      }
      p += k; if (*p) p++;
    }
    d[u] = 0; }
  ok = pxRelayUrl(id, fonte, !strcmp(fontecab_tipo(fonte), "m3u8"), saida, n);
  pthread_mutex_unlock(&trava);
  if (ok) { printf("[relay] %u: aberto (%s)\n", id, fontecab_tipo(fonte)); fflush(stdout); }
  return ok;
}

int proxyts_redirecionou(void) {
  unsigned s = atomic_load(&sessaoAtual);
  return s && atomic_load(&sessaoRedirecionada) == s;
}

int proxyts_url(const char *fonte, char *saida, size_t n) {
  unsigned s;
  if (!fonte || !fonte[0] || !saida || n < 40) return 0;
  pthread_mutex_lock(&trava);
  if (!pxSubir()) { pthread_mutex_unlock(&trava); return 0; }
  if (cancelarEmCurso) __atomic_store_n(cancelarEmCurso, 1, __ATOMIC_RELEASE);
  pxFluxoParar();
  snprintf(fonteAtual, sizeof fonteAtual, "%s", fonte);
  snprintf(cabsAtual, sizeof cabsAtual, "%s", cabsPendentes);
  s = atomic_fetch_add(&sessaoAtual, 1) + 1;
  pthread_mutex_unlock(&trava);
  snprintf(saida, n, "http://127.0.0.1:%d/live.ts?s=%u", porta, s);
  return 1;
}

void proxyts_parar(void) {
  pthread_mutex_lock(&trava);
  if (cancelarEmCurso) __atomic_store_n(cancelarEmCurso, 1, __ATOMIC_RELEASE);
  pxFluxoParar();
  atomic_fetch_add(&sessaoAtual, 1);
  fonteAtual[0] = 0;
  cabsAtual[0] = 0;
  pthread_mutex_unlock(&trava);
}

int proxyts_e_url(const char *url) {
  return url && !strncmp(url, "http://127.0.0.1:", 17) &&
         (strstr(url, "/live.ts?s=") || (strchr(url + 17, '/') && !strncmp(strchr(url + 17, '/'), "/r/", 3)));
}

const char *proxyts_resolver(const char *url, char *buf, size_t n) {
  if (url && !strncmp(url, PROXYTS_PREFIXO, 8)) {
    if (proxyts_url(url + 8, buf, n)) return buf;
    return url + 8;
  }
  if (url && !strncmp(url, PROXYTS_RELAY, 8)) {
    if (atomic_load(&sessaoAtual) && fonteAtual[0]) proxyts_parar();
    if (pxRelayAbrir(url + 8, buf, n)) return buf;
    return url + 8;
  }
  if (atomic_load(&sessaoAtual) && fonteAtual[0]) proxyts_parar();
  return url;
}

#endif
