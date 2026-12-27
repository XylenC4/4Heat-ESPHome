#ifndef SHA256_H
#define SHA256_H
#include <stdint.h>
typedef struct { uint32_t h[8], len; uint8_t b[64]; } sha256_t;
void sha256_init(sha256_t *s);
void sha256_add(sha256_t *s, const uint8_t *p, uint32_t n);
void sha256_end(sha256_t *s, uint8_t out[32]);
#endif
