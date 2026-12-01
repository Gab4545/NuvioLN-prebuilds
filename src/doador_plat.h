// AUDIO FROM ANOTHER SOURCE (the donor): where the shared UI for it is built
// (the audio menu's language pages, hold OK in the source list, the Settings
// sheet, the series memory). Samsung .tpk (dts/doador_tpk.c), LG webOS
// (dts/doador_webos.c) and Android (dts/doador_android.c). The .wgt
// (WebAssembly) and the desktop builds keep the old pages (faixas_fonte.inc).
// Whether a donor can play right now is still doa_disponivel() at run time.
#ifndef NV_DOADOR_PLAT_H
#define NV_DOADOR_PLAT_H
#if defined(NV_TPK) || defined(NV_WEBOS) || defined(NV_ANDROID)
#define NV_DOADOR 1
#endif
#endif
