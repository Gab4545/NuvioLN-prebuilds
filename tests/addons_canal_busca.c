#define rede_baixar_st fixture_download_st
#define rede_baixar fixture_download
#define main addonslista_fixture_main
#include "addonslista.c"
#undef main
#undef rede_baixar
#undef rede_baixar_st
char *rede_baixar(const char *url, int seconds);
char *rede_baixar_st(const char *url, int seconds, const char *const *headers, int *status);
#include "../src/addons.c"
#include <assert.h>
#include <string.h>

// Guia de TV: catalogo de canal com `search` obrigatorio nao e fonte, `skip` so
// vale quando declarado, e um addon pode declarar mais de 4 catalogos de canal.
// Manifestos reais (TwitchIO e Nuvio Live Sports), com as listas de genre cortadas.
static const char *twitch =
  "{\"id\":\"community.twitch.lives\",\"name\":\"TwitchIO\",\"resources\":[\"catalog\",\"meta\",\"stream\"],"
  "\"types\":[\"tv\",\"series\"],\"catalogs\":["
  "{\"type\":\"tv\",\"id\":\"twitch-top\",\"name\":\"Lives por jogo\",\"extra\":[{\"name\":\"genre\",\"isRequired\":false,\"options\":[\"IRL\",\"Chess\"]}]},"
  "{\"type\":\"tv\",\"id\":\"twitch-fr\",\"name\":\"Lives FR\",\"extra\":[{\"name\":\"genre\",\"isRequired\":false,\"options\":[\"IRL\"]}]},"
  "{\"type\":\"tv\",\"id\":\"twitch-find\",\"name\":\"Lives\",\"extra\":[{\"name\":\"search\",\"isRequired\":true}]},"
  "{\"type\":\"series\",\"id\":\"twitch-vods\",\"name\":\"Rediffusions\",\"extra\":[{\"name\":\"search\",\"isRequired\":false}]}]}";
static const char *sports =
  "{\"id\":\"community.nuvio.live-sports\",\"name\":\"Sports\",\"resources\":[\"catalog\",\"meta\",\"stream\"],"
  "\"types\":[\"tv\",\"series\",\"channel\"],\"catalogs\":["
  "{\"type\":\"tv\",\"id\":\"nuvio_sports_live\",\"name\":\"Live\",\"extra\":[{\"name\":\"genre\",\"options\":[\"Football\"],\"isRequired\":false},{\"name\":\"search\",\"isRequired\":false}]},"
  "{\"type\":\"tv\",\"id\":\"nuvio_sports_networks\",\"name\":\"24/7\",\"extra\":[{\"name\":\"search\",\"isRequired\":false},{\"name\":\"skip\",\"isRequired\":false}]},"
  "{\"type\":\"tv\",\"id\":\"nuvio_sports_football\",\"name\":\"Soccer\",\"extra\":[{\"name\":\"search\",\"isRequired\":false}]},"
  "{\"type\":\"tv\",\"id\":\"nuvio_sports_upcoming\",\"name\":\"Upcoming\",\"extra\":[{\"name\":\"search\",\"isRequired\":false}]}]}";

char *rede_baixar(const char *url, int s) { (void)url; (void)s; return NULL; }
char *rede_baixar_st(const char *url, int seconds, const char *const *headers, int *status) {
  (void)url; (void)seconds; (void)headers; if (status) *status = 0; return NULL;
}

int main(void) {
  AddCatCanal c[ADD_CANAL_MAX];
  AddonRemoto lista[3];
  memset(lista, 0, sizeof lista);
  char many[2048] = "{\"id\":\"many\",\"resources\":[\"catalog\"],\"catalogs\":[";
  assert(ADD_CANAL_MAX >= 12);
  snprintf(lista[0].nome, sizeof lista[0].nome, "Twitch");
  snprintf(lista[0].url, sizeof lista[0].url, "https://twitch.test/manifest.json"); lista[0].ativo = 1;
  snprintf(lista[1].nome, sizeof lista[1].nome, "Sports");
  snprintf(lista[1].url, sizeof lista[1].url, "https://sports.test/manifest.json"); lista[1].ativo = 1;
  snprintf(lista[2].nome, sizeof lista[2].nome, "Many");
  snprintf(lista[2].url, sizeof lista[2].url, "https://many.test/manifest.json"); lista[2].ativo = 1;
  assert(addons_definir_lista(lista, 3));
  addons_manifesto_lido(0, twitch);
  addons_manifesto_lido(1, sports);

  assert(addons_catalogos_canal(0, c, ADD_CANAL_MAX) == 3);          // series nao conta
  assert(!strcmp(c[0].id, "twitch-top")  && !c[0].exigeBusca && !c[0].aceitaSkip);
  assert(!strcmp(c[1].id, "twitch-fr")   && !c[1].exigeBusca && !c[1].aceitaSkip);
  assert(!strcmp(c[2].id, "twitch-find") &&  c[2].exigeBusca);       // search obrigatorio

  assert(addons_catalogos_canal(1, c, ADD_CANAL_MAX) == 4);
  assert(!strcmp(c[0].id, "nuvio_sports_live")     && !c[0].exigeBusca && !c[0].aceitaSkip);
  assert(!strcmp(c[1].id, "nuvio_sports_networks") && !c[1].exigeBusca &&  c[1].aceitaSkip);
  assert(!c[2].exigeBusca && !c[2].aceitaSkip && !c[3].exigeBusca && !c[3].aceitaSkip);

  for (int i = 0; i < 6; i++) {
    char one[96];
    snprintf(one, sizeof one, "%s{\"type\":\"tv\",\"id\":\"c%d\",\"name\":\"C%d\"}", i ? "," : "", i, i);
    strcat(many, one);
  }
  strcat(many, "]}");
  addons_manifesto_lido(2, many);
  assert(addons_catalogos_canal(2, c, ADD_CANAL_MAX) == 6);          // antes parava em 4

  puts("addons_canal_busca: ok");
  return 0;
}
