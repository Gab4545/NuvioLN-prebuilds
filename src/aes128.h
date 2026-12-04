// AES-128 (FIPS-197) so para DECIFRAR, em CBC: o HLS "METHOD=AES-128" da
// Live TV (proxyts.c). Sem biblioteca: o FFmpeg nao esta em todo alvo do proxy.
#ifndef NV_AES128_H
#define NV_AES128_H
#include <stddef.h>
#include <stdint.h>

// Chaves de rodada da cifra inversa (44 palavras), prontas para decifrar.
typedef struct { uint32_t dk[44]; } Aes128;

void aes128_chave(Aes128 *a, const unsigned char chave[16]);
// Um bloco de 16 bytes, no lugar.
void aes128_decifrar_bloco(const Aes128 *a, unsigned char b[16]);
// CBC no lugar; `n` multiplo de 16 (o resto fica como esta). `iv` nao muda.
void aes128_cbc_decifrar(const Aes128 *a, const unsigned char iv[16], unsigned char *d, size_t n);
// Tira o PKCS#7 do fim: devolve o tamanho sem ele (ou `n` se o fim nao e PKCS#7).
size_t aes128_sem_pkcs7(const unsigned char *d, size_t n);

#endif
