// Android audio output row (AJ_DTS_AC3): options, default, key, the export to
// NvPlayer.kt (ajustes_android_saida_audio) and the migration of the old
// "DTS convertido em" (dtsSaidaLocal: 0 Original, 1 Estereo). Other platforms
// keep their options. Real tables and reader, without a player or device.
// tests/ajustes_saida_android.sh links it with every source twice: plain, and
// with SAIDA_ANDROID, which turns on NV_ANDROID for ajustes.c only.
#ifdef SAIDA_ANDROID
#define NV_ANDROID 1   // only for ajustes.c: the other sources stay desktop
void android_limpar_cache(void) {}
void extplayer_atualizar_apps(void) {}
int extplayer_n_apps(void) { return 0; }
const char *extplayer_app_pkg(int i) { (void)i; return ""; }
const char *extplayer_app_nome(int i) { (void)i; return ""; }
void android_baixar_registro(const char *a, const char *b, const char *c) { (void)a; (void)b; (void)c; }
#endif
#include "../src/ajustes.c"
#include <assert.h>
#include <unistd.h>

#ifdef NV_ANDROID
static void ler(const char *dir, const char *conteudo) {
  char p[700];
  FILE *f;
  snprintf(p, sizeof p, "%s/ajustes.txt", dir);
  f = fopen(p, "w");
  assert(f);
  fputs(conteudo, f);
  fclose(f);
  memcpy(valor, valorPadrao, sizeof valor);   // a fresh start, like the app
  ajustes_dir(dir);
}
#endif

int main(void) {
#ifdef NV_ANDROID
  static const char *esperado[] = { "Automático", "Original", "LPCM 24 bits", "LPCM 16 bits",
                                    "Dolby Digital 5.1", "Dolby Digital+ 5.1", "Dolby Digital 2.0", "Estéreo" };
  char dir[] = "/tmp/nuvio-saida-android-XXXXXX";
  int i;
  assert(OPCOES[AJ_DTS_AC3].n == 8);
  for (i = 0; i < 8; i++) assert(!strcmp(OPCOES[AJ_DTS_AC3].valores[i], esperado[i]));
  assert(!strcmp(CHAVE[AJ_DTS_AC3], "audioSaidaLocal"));
  assert(somenteDesteAparelho(AJ_DTS_AC3));
  assert(valorPadrao[AJ_DTS_AC3] == 0);                 // Auto for new installs
  for (i = 0; i < 8; i++) {
    valor[AJ_DTS_AC3] = i;
    assert(ajustes_android_saida_audio() == i);
    assert(ajustes_android_estereo() == (i == 7));
    assert(!ajustes_dts_desligado());                   // no "Off" here: 2 is LPCM 24 bits
  }
  valor[AJ_DTS_AC3] = 9;
  assert(ajustes_android_saida_audio() == 0);           // out of range reads as Auto
  assert(mkdtemp(dir));
  ler(dir, "dtsSaidaLocal 0\n");
  assert(valor[AJ_DTS_AC3] == 1);                       // Original stays Original
  ler(dir, "dtsSaidaLocal 1\n");
  assert(valor[AJ_DTS_AC3] == 7 && ajustes_android_estereo());   // Stereo stays Stereo
  ler(dir, "dtsSaidaLocal 1\naudioSaidaLocal 4\n");
  assert(valor[AJ_DTS_AC3] == 4);                       // the new key wins
  ler(dir, "audioSaidaLocal 5\ndtsSaidaLocal 0\n");
  assert(valor[AJ_DTS_AC3] == 5);                       // in any order
  ler(dir, "audioSaidaLocal 12\n");
  assert(valor[AJ_DTS_AC3] == 0);                       // invalid: the default
  ler(dir, "\n");
  assert(valor[AJ_DTS_AC3] == 0);                       // nothing saved: Auto
  {
    char p[700];
    snprintf(p, sizeof p, "%s/ajustes.txt", dir);
    unlink(p);
  }
  puts("ajustes_saida_android: android options, export and migration ok");
#else
  // Other platforms: options untouched, nothing exported.
  assert(ajustes_android_saida_audio() == 0);
#ifdef NV_TPK
  assert(OPCOES[AJ_DTS_AC3].n == 3 && !strcmp(CHAVE[AJ_DTS_AC3], "dtsTpkLocal"));
#else
  assert(OPCOES[AJ_DTS_AC3].n == 3 && !strcmp(CHAVE[AJ_DTS_AC3], "dtsSaidaLocal"));
  assert(!strcmp(OPCOES[AJ_DTS_AC3].valores[0], "Estéreo (AAC)"));
#endif
  puts("ajustes_saida_android: other platform unchanged");
#endif
  return 0;
}
