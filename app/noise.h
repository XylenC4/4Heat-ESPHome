#ifndef NOISE_H
#define NOISE_H
#include <stdint.h>

/* ESPHome API encryption: Noise_NNpsk0_25519_ChaChaPoly_SHA256, prologue
   "NoiseAPIInit\0\0", the module is the responder. Frames on the wire:
   0x01, length (16 bit, big endian), data. After the handshake the data is
   ChaCha20-Poly1305 (RFC 8439) of: type (16 bit), length (16 bit), payload.

   One X25519 takes about 1.9 s at 8 MHz; a handshake needs two. */

typedef struct {
	uint8_t  k_rx[32], k_tx[32];
	uint32_t n_rx, n_tx;
	uint8_t  ready;              /* handshake done */
} noise_t;

/* Answer the client's handshake message m[0..n) (its "e" and an empty
   encrypted payload, after the 0x00 byte). On success writes the reply
   (e + tag, 48 bytes) to out and fills st; returns 48. 0 = wrong key or
   broken message. */
int noise_handshake(noise_t *st, const uint8_t psk[32], const uint8_t *m, int n, uint8_t out[48]);

/* In place: c[0..n) ciphertext with its 16-byte tag at the end -> plaintext
   of n-16 bytes. 0 = forged or damaged. */
int noise_decrypt(noise_t *st, uint8_t *c, int n);
/* In place: p[0..n) -> ciphertext, the tag written to p[n..n+16). */
void noise_encrypt(noise_t *st, uint8_t *p, int n);

#endif
