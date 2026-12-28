#ifndef APIKEY_H
#define APIKEY_H
#include <stdint.h>

/* Encryption key of the ESPHome API (32 bytes, shown base64 like ESPHome's
   "api: encryption: key:"), in its own flash row (APIKEY_BASE). No key = the
   API is plaintext, as before. */
const uint8_t *apikey_get(void);                 /* 0 = encryption off */
int  apikey_set(const uint8_t key[32]);          /* 0 = turn off; 1 = saved */
int  apikey_b64(char out[45]);                   /* base64 of the key, 0 if none */
int  apikey_from_b64(const char *s, int n, uint8_t key[32]);   /* 1 = a valid 32-byte key */

#endif
