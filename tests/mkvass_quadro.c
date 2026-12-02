// #412: a publicacao de um lote ASS nao pode segurar o passo do quadro.
// Owner 02/12/2026 (logs 17-18): nem a PRIMEIRA carga (documento inteiro, a
// que congelou o app 0,45 s), e fontes que chegam com a legenda na tela entram
// sem recarregar o documento.
#include "../src/mkvass.c"
#include <assert.h>
#include <stdatomic.h>
static atomic_int publicando, definindo, definirChamado, tardeChamado;
int legenda_ligada_em(unsigned g) { return g == 7; }
unsigned legenda_geracao(void) { return 7; }
unsigned legenda_definir_corpo_se(const char *c, unsigned g) {
  (void)c; atomic_fetch_add(&definirChamado, 1); atomic_store(&definindo, 1); usleep(200000); return g;
}
void assrender_limpar_fontes(void) {}
int assrender_adicionar_fonte(const char *n, const void *d, size_t t) { (void)n; (void)d; (void)t; return 1; }
int assrender_fontes_tarde(void) { atomic_fetch_add(&tardeChamado, 1); return 1; }
int legenda_atualizar_corpo_se(const char *c, unsigned g) {
  (void)c; atomic_store(&publicando, 1); usleep(200000); return g == 7;
}
static void *entregarTeste(void *arg) { assert(entregarCorpoSeAtual(arg, "ASS")); return NULL; }
// The frame's calls into mkvass while a delivery parses: how long they waited.
static long quadroDurante(atomic_int *sinal, double pos) {
  long inicio;
  while (!atomic_load(sinal)) usleep(1000);
  inicio = agoraMs();
  mkvass_passo(pos); mkvass_folga(5.0); assert(mkvass_estado() == MKVASS_COLHENDO);
  return agoraMs() - inicio;
}
int main(void) {
  Fio f = {0}; pthread_t fio; long ms;
  S.geracao = f.g = 1; f.legG = 7; f.entregas = 1; S.estado = MKVASS_COLHENDO;
  assert(!pthread_create(&fio, NULL, entregarTeste, &f));
  ms = quadroDurante(&publicando, 123.0);
  pthread_join(fio, NULL);
  printf("quadro durante publicacao ASS: %ld ms\n", ms);
  assert(ms < 50 && S.pos == 123.0 && f.entregas == 2);

  // The first load parses the whole document: the frame must not wait for it.
  { Fio p = {0};
    p.g = S.geracao; p.legG = 7; p.entregas = 0;
    assert(!pthread_create(&fio, NULL, entregarTeste, &p));
    ms = quadroDurante(&definindo, 124.0);
    pthread_join(fio, NULL);
    printf("quadro durante a primeira carga: %ld ms\n", ms);
    assert(ms < 50 && S.pos == 124.0 && p.entregas == 1 && atomic_load(&definirChamado) == 1); }

  // Fonts that arrive with the track on screen: added, no new document.
  { Fio q = {0};
    q.g = S.geracao; q.legG = 7; q.entregas = 3; q.fontesTarde = 1;
    assert(entregarCorpoSeAtual(&q, "ASS"));
    printf("fontes tarde: refeitas %d vez(es), documentos novos %d\n",
           atomic_load(&tardeChamado), atomic_load(&definirChamado) - 1);
    assert(atomic_load(&tardeChamado) == 1 && atomic_load(&definirChamado) == 1 && !q.fontesTarde && q.entregas == 4); }

  S.geracao++;
  assert(!entregarCorpoSeAtual(&f, "obsoleto"));
  puts("ok: quadro livre (lote e primeira carga), fontes tarde sem recarga, geracao antiga descartada");
}
