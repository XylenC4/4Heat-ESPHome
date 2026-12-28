/* Noise_NNpsk0_25519_ChaChaPoly_SHA256 responder for the ESPHome API, see noise.h.
   Pattern: -> psk, e   <- e, ee. With a psk, every "e" also goes into MixKey. */
#include <string.h>
#include "noise.h"
#include "sha256.h"
#include "monocypher.h"
#include "auth.h"
#include "wdt.h"

static void hmac(const uint8_t key[32], const uint8_t *a, int an, const uint8_t *b, int bn, uint8_t out[32])
{
	uint8_t pad[64];
	sha256_t s;
	int i;
	for (i = 0; i < 64; i++) pad[i] = (uint8_t)((i < 32 ? key[i] : 0) ^ 0x36);
	sha256_init(&s); sha256_add(&s, pad, 64); sha256_add(&s, a, (uint32_t)an); if (bn) sha256_add(&s, b, (uint32_t)bn);
	sha256_end(&s, out);
	for (i = 0; i < 64; i++) pad[i] ^= 0x36 ^ 0x5C;
	sha256_init(&s); sha256_add(&s, pad, 64); sha256_add(&s, out, 32); sha256_end(&s, out);
}

/* HKDF of the Noise spec: o1, o2 (and o3 if given) from chaining key ck and ikm */
static void hkdf(const uint8_t ck[32], const uint8_t *ikm, int n, uint8_t o1[32], uint8_t o2[32], uint8_t *o3)
{
	uint8_t t[32], c = 1;
	hmac(ck, ikm, n, 0, 0, t);
	hmac(t, &c, 1, 0, 0, o1);
	c = 2; hmac(t, o1, 32, &c, 1, o2);
	if (o3) { c = 3; hmac(t, o2, 32, &c, 1, o3); }
}

static void nonce(uint8_t n12[12], uint32_t n) { memset(n12, 0, 12); n12[4] = (uint8_t)n; n12[5] = (uint8_t)(n >> 8); n12[6] = (uint8_t)(n >> 16); n12[7] = (uint8_t)(n >> 24); }

/* RFC 8439 tag over ad and ciphertext c */
static void tag(const uint8_t k[32], const uint8_t n12[12], const uint8_t *ad, int an, const uint8_t *c, int cn, uint8_t out[16])
{
	static const uint8_t zero[16];
	uint8_t pk[64], len[16];
	crypto_poly1305_ctx p;
	memset(pk, 0, 64);
	crypto_chacha20_ietf(pk, pk, 64, k, n12, 0);
	crypto_poly1305_init(&p, pk);
	crypto_poly1305_update(&p, ad, (size_t)an); crypto_poly1305_update(&p, zero, (size_t)((16 - an % 16) % 16));
	crypto_poly1305_update(&p, c, (size_t)cn);  crypto_poly1305_update(&p, zero, (size_t)((16 - cn % 16) % 16));
	memset(len, 0, 16); len[0] = (uint8_t)an; len[1] = (uint8_t)(an >> 8); len[8] = (uint8_t)cn; len[9] = (uint8_t)(cn >> 8);
	crypto_poly1305_update(&p, len, 16);
	crypto_poly1305_final(&p, out);
}

static void seal(const uint8_t k[32], uint32_t n, const uint8_t *ad, int an, uint8_t *p, int pn)
{
	uint8_t n12[12];
	nonce(n12, n);
	crypto_chacha20_ietf(p, p, (size_t)pn, k, n12, 1);
	tag(k, n12, ad, an, p, pn, p + pn);
}

static int open_(const uint8_t k[32], uint32_t n, const uint8_t *ad, int an, uint8_t *c, int cn)
{
	uint8_t n12[12], t[16];
	if (cn < 16) return 0;
	nonce(n12, n);
	tag(k, n12, ad, an, c, cn - 16, t);
	if (crypto_verify16(t, c + cn - 16)) return 0;
	crypto_chacha20_ietf(c, c, (size_t)(cn - 16), k, n12, 1);
	return 1;
}

static void mixhash(uint8_t h[32], const uint8_t *d, int n)
{
	sha256_t s;
	sha256_init(&s); sha256_add(&s, h, 32); sha256_add(&s, d, (uint32_t)n); sha256_end(&s, h);
}

int noise_handshake(noise_t *st, const uint8_t psk[32], const uint8_t *m, int n, uint8_t out[48])
{
	static const char name[] = "Noise_NNpsk0_25519_ChaChaPoly_SHA256";
	static const uint8_t prologue[14] = "NoiseAPIInit\0";
	uint8_t h[32], ck[32], k[32], t[32], e[32], dh[32], tg[16];
	sha256_t s;
	int ok = 0;
	memset(st, 0, sizeof(*st));
	if (n != 48) return 0;
	sha256_init(&s); sha256_add(&s, (const uint8_t *)name, sizeof(name) - 1); sha256_end(&s, h);
	memcpy(ck, h, 32);
	mixhash(h, prologue, 14);
	/* -> psk */
	hkdf(ck, psk, 32, ck, t, k); mixhash(h, t, 32);
	/* -> e */
	mixhash(h, m, 32);
	hkdf(ck, m, 32, ck, k, 0);
	/* empty payload: only its tag, with nonce 0 */
	memcpy(tg, m + 32, 16);
	if (!open_(k, 0, h, 32, tg, 16)) goto out;
	mixhash(h, m + 32, 16);
	/* <- e (our ephemeral key) */
	auth_random(e); auth_random(e + 16);
	wdt_kick();
	crypto_x25519_public_key(out, e);
	wdt_kick();
	mixhash(h, out, 32);
	hkdf(ck, out, 32, ck, k, 0);
	/* <- ee */
	crypto_x25519(dh, e, m);
	wdt_kick();
	hkdf(ck, dh, 32, ck, k, 0);
	/* empty payload */
	seal(k, 0, h, 32, out + 32, 0);
	/* split: the initiator sends with the first key, we with the second */
	hkdf(ck, 0, 0, st->k_rx, st->k_tx, 0);
	st->ready = 1;
	ok = 48;
out:
	crypto_wipe(e, 32); crypto_wipe(k, 32); crypto_wipe(ck, 32); crypto_wipe(dh, 32);
	return ok;
}

int noise_decrypt(noise_t *st, uint8_t *c, int n)
{
	if (!st->ready || !open_(st->k_rx, st->n_rx, 0, 0, c, n)) return 0;
	st->n_rx++;
	return 1;
}

void noise_encrypt(noise_t *st, uint8_t *p, int n)
{
	seal(st->k_tx, st->n_tx++, 0, 0, p, n);
}
