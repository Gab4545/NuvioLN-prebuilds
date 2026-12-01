// Subtitle texture atlas (02/12/2026): gfx_lote_* must put the same pixels on
// the screen as one gfx_rect(GFX_MARCA) per image, and leave gfx_rect's state
// as it found it. Real GLES2 (Mesa EGL, offscreen pbuffer), gfx.c itself.
//
// Images: random alpha bitmaps, some at fractional positions, some drawn at
// 2x (the soft pass upscaled: linear filtering over the 1-texel edge copy),
// spread over 3 atlas pages with interleaved page use. Path A: one texture per
// image, gfx_rect. Path B: the same images in atlas pages (with the edge copy
// assrender.c makes), one gfx_lote_desenhar. Then a gfx_rect after the batch
// (state restored).
#include "../src/gfx.c"
#include <EGL/egl.h>
#include <assert.h>

/* The rest of the app, as far as gfx.c reaches it: settings at their defaults. */
void ajustes_acento(float *r, float *g, float *b) { *r = *g = *b = 1.0f; }
float ajustes_acento_tinta(float *r, float *g, float *b) { *r = *g = *b = 1.0f; return 0.0f; }
int ajustes_foco_acento(void) { return 0; }
int ajustes_profundidade(void) { return 0; }
float ajustes_profundidade_brilho(void) { return 0.0f; }
float ajustes_suavizar_degrades(void) { return 0.0f; }
int ajustes_tinta_foco(void) { return 0; }
int ajustes_vidro(void) { return 0; }
int ajustes_vidro_contorno(void) { return 0; }
int ajustes_vidro_fosco(void) { return 0; }
float ajustes_vidro_opacidade(void) { return 0.78f; }
int ajustes_vidro_qualidade(void) { return 0; }
void gpun_descartar_cor(int padrao) { (void)padrao; }
float nv_acento_viva[3], nv_ambiente_forca, nv_ambiente_viva[4][3], nv_cor_fundo_viva[3], nv_grad_viva[3][3], nv_luz_viva[3], nv_tempo_viva;
int nv_grad_ativo, perftv_enabled, perftv_uploads, perftv_blur, perftv_glass;
GLuint tex_obter_icone(const char *caminho, float largLayout) { (void)caminho; (void)largLayout; return 0; }
GLuint tex_obter_larg(const char *caminho, float largLayout) { (void)caminho; (void)largLayout; return 0; }
SDL_Surface *IMG_Load_RW(SDL_RWops *src, int freesrc) { (void)src; (void)freesrc; return NULL; }

#define W 640
#define H 360
#define N 40
#define LADO 256

typedef struct { int w, h; unsigned char *b; float x, y, e, r, g, bl, a; int pag, ax, ay; GLuint tex; } Img;
static Img im[N];
static GLuint pagina[3];
static unsigned char *pagBuf[3];

static unsigned semente = 12345;
static unsigned aleat(void) { semente = semente * 1103515245u + 12345u; return semente >> 8; }

static void ler(unsigned char *dst) { glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, dst); }
static void limpar(void) { glClearColor(0.3f, 0.35f, 0.4f, 1.0f); glClear(GL_COLOR_BUFFER_BIT); }

static void desenharA(int i) {
  gfx_rect((GfxRect){ im[i].x, im[i].y, im[i].w / im[i].e, im[i].h / im[i].e }, im[i].tex, GFX_MARCA,
           0, 0, 0, 0, im[i].r, im[i].g, im[i].bl, im[i].a);
}

static int comparar(const char *nome, const unsigned char *a, const unsigned char *b) {
  int i, mx = 0, n = 0;
  for (i = 0; i < W * H * 4; i++) { int d = abs((int)a[i] - (int)b[i]); if (d > mx) mx = d; if (d > 1) n++; }
  printf("%s: %s (largest difference %d/255, %d channels over 1)\n", mx <= 1 ? "PASS" : "FAIL", nome, mx, n);
  return mx > 1;
}

int main(void) {
  EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  EGLint cfgAttr[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
                       EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE };
  EGLint pbAttr[] = { EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE }, ctxAttr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
  EGLConfig cfg; EGLint nc = 0;
  EGLSurface s; EGLContext c;
  unsigned char *A = malloc(W * H * 4), *B = malloc(W * H * 4);
  GfxLoteQuad q[N];
  int i, falhou = 0, topo[3] = {0, 0, 0}, xs[3] = {0, 0, 0}, alt[3] = {0, 0, 0};
  assert(d != EGL_NO_DISPLAY && eglInitialize(d, NULL, NULL));
  assert(eglChooseConfig(d, cfgAttr, &cfg, 1, &nc) && nc == 1);
  s = eglCreatePbufferSurface(d, cfg, pbAttr);
  eglBindAPI(EGL_OPENGL_ES_API);
  c = eglCreateContext(d, cfg, EGL_NO_CONTEXT, ctxAttr);
  assert(s != EGL_NO_SURFACE && c != EGL_NO_CONTEXT && eglMakeCurrent(d, s, s, c));
  glViewport(0, 0, W, H);
  gfx_tamanho_alvo(W, H);
  uTelaW = W; uTelaH = H;   // layout = pixels here
  assert(gfx_iniciar());
  assert(gfx_lote_disponivel());

  for (i = 0; i < 3; i++) { pagBuf[i] = calloc(LADO * LADO, 1); }
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  for (i = 0; i < N; i++) {
    Img *m = &im[i];
    int k, p;
    m->w = 3 + (int)(aleat() % 40); m->h = 3 + (int)(aleat() % 30);
    m->b = malloc((size_t)m->w * m->h);
    for (k = 0; k < m->w * m->h; k++) m->b[k] = (unsigned char)(aleat() & 255);
    m->e = (i % 4 == 3) ? 0.5f : 1.0f;                       // every 4th: a soft-pass image drawn at 2x
    m->x = (float)(aleat() % (W - 100)) + ((i % 3 == 1) ? 0.37f : 0.0f);
    m->y = (float)(aleat() % (H - 80)) + ((i % 5 == 2) ? 0.61f : 0.0f);
    m->r = (aleat() % 256) / 255.0f; m->g = (aleat() % 256) / 255.0f; m->bl = (aleat() % 256) / 255.0f;
    m->a = 0.4f + (aleat() % 154) / 255.0f;
    /* per-image texture, as ass_tc_subir */
    glGenTextures(1, &m->tex);
    glBindTexture(GL_TEXTURE_2D, m->tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA, m->w, m->h, 0, GL_ALPHA, GL_UNSIGNED_BYTE, m->b);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    /* atlas place: pages interleaved (i % 3), shelves, 1-texel edge copy */
    p = m->pag = (int)(aleat() % 3);
    if (xs[p] + m->w + 2 > LADO) { topo[p] += alt[p]; xs[p] = 0; alt[p] = 0; }
    m->ax = xs[p] + 1; m->ay = topo[p] + 1;
    for (k = -1; k <= m->h; k++) {
      int sy = k < 0 ? 0 : k >= m->h ? m->h - 1 : k, xx;
      for (xx = -1; xx <= m->w; xx++) {
        int sx = xx < 0 ? 0 : xx >= m->w ? m->w - 1 : xx;
        pagBuf[p][(m->ay + k) * LADO + m->ax + xx] = m->b[sy * m->w + sx];
      }
    }
    xs[p] += m->w + 2; if (m->h + 2 > alt[p]) alt[p] = m->h + 2;
    assert(topo[p] + alt[p] <= LADO);
  }
  for (i = 0; i < 3; i++) {
    glGenTextures(1, &pagina[i]);
    glBindTexture(GL_TEXTURE_2D, pagina[i]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA, LADO, LADO, 0, GL_ALPHA, GL_UNSIGNED_BYTE, pagBuf[i]);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  }
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  gfx_tex_esquecer(0);
  for (i = 0; i < N; i++) {
    Img *m = &im[i];
    q[i] = (GfxLoteQuad){ m->x, m->y, m->w / m->e, m->h / m->e,
                          (float)m->ax / LADO, (float)m->ay / LADO, (float)(m->ax + m->w) / LADO, (float)(m->ay + m->h) / LADO,
                          m->r, m->g, m->bl, m->a, (float)m->pag };
  }

  /* A: per image. */
  limpar();
  for (i = 0; i < N; i++) desenharA(i);
  ler(A);
  /* B: one batched call over the 3 pages. */
  limpar();
  assert(gfx_lote_carregar(q, N, 1));
  gfx_lote_desenhar(pagina, 3, 0, N);
  ler(B);
  falhou |= comparar("one batched draw over 3 pages == one gfx_rect per image", A, B);
  /* Same buffer, cached (version unchanged), drawn in two runs with a gfx_rect between. */
  limpar();
  for (i = 0; i < 20; i++) desenharA(i);
  desenharA(20);
  for (i = 21; i < N; i++) desenharA(i);
  ler(A);
  limpar();
  assert(gfx_lote_carregar(q, N, 1));
  gfx_lote_desenhar(pagina, 3, 0, 20);
  desenharA(20);                     /* gfx_rect between two runs: its state must be intact */
  gfx_lote_desenhar(pagina, 3, 21, N - 21);
  ler(B);
  falhou |= comparar("two runs with a per-image gfx_rect between them", A, B);

  /* Group opacity and player brightness apply as in gfx_rect. */
  gfx_opacidade_grupo = 0.6f; gfx_osd_mult = 0.7f;
  limpar();
  for (i = 0; i < N; i++) desenharA(i);
  ler(A);
  limpar();
  assert(gfx_lote_carregar(q, N, 2));
  gfx_lote_desenhar(pagina, 3, 0, N);
  ler(B);
  falhou |= comparar("group opacity 0.6 + player brightness 0.7", A, B);
  gfx_opacidade_grupo = 1.0f; gfx_osd_mult = 1.0f;

  gfx_encerrar();
  eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
  eglTerminate(d);
  return falhou;
}
