#ifndef SHA1_SHIM_H
#define SHA1_SHIM_H
#include <stdint.h>
#include <stddef.h>
typedef struct { uint32_t h[5]; uint64_t len; uint8_t buf[64]; uint32_t n; } SHA1_CTX;
void SHA1Init(SHA1_CTX *c);
void SHA1Update(SHA1_CTX *c, const void *d, unsigned int n);
void SHA1Final(unsigned char out[20], SHA1_CTX *c);
#endif
