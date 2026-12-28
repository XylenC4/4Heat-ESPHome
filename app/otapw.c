#include <stdint.h>
#include <string.h>
#include "otapw.h"
#include "nvm.h"
#include "flash_map.h"
#include "sha256.h"
#include "dbg.h"

#define OTAPW_MAGIC  0x3157504Fu    /* "OPW1": plain, up to 1.13 */
#define OTAPW_MAGIC2 0x3257504Fu    /* "OPW2": salted hash */
#define OTAPW_ROUNDS 16u      /* ~0.1 s at 8 MHz: the serial queue holds 0.13 s */

typedef struct { uint32_t magic; char pw[OTAPW_MAX]; uint32_t crc; } otapw_t;     /* pw: zero padded */
typedef struct { uint32_t magic; uint8_t salt[16], hash[32]; uint32_t crc; } otapw2_t;

#define STORED  ((const otapw_t *)OTAPW_BASE)
#define STORED2 ((const otapw2_t *)OTAPW_BASE)

static int kind(void)               /* 0 none, 1 plain, 2 hash */
{
	if (STORED2->magic == OTAPW_MAGIC2 && crc32((const uint8_t *)STORED2, sizeof(otapw2_t) - 4) == STORED2->crc) return 2;
	if (STORED->magic == OTAPW_MAGIC && crc32((const uint8_t *)STORED, sizeof(otapw_t) - 4) == STORED->crc) return 1;
	return 0;
}

int otapw_is_set(void) { return kind() != 0; }

static void hash(const uint8_t salt[16], const char *pw, int n, uint8_t out[32])
{
	sha256_t h;
	uint32_t i;
	sha256_init(&h); sha256_add(&h, salt, 16); sha256_add(&h, (const uint8_t *)pw, (uint32_t)n); sha256_end(&h, out);
	for (i = 1; i < OTAPW_ROUNDS; i++) {
		sha256_init(&h); sha256_add(&h, out, 32); sha256_add(&h, salt, 16); sha256_add(&h, (const uint8_t *)pw, (uint32_t)n); sha256_end(&h, out);
	}
}

static int is_default(const char *pw, int n)
{
	return n == (int)sizeof(OTAPW_DEFAULT) - 1 && !memcmp(pw, OTAPW_DEFAULT, (size_t)n);
}

int otapw_check(const char *pw, int n)
{
	uint8_t diff = 0, h[32];
	int i, k = kind();
	if (!k) return 0;                         /* none set yet: nothing matches */
	if (n < OTAPW_MIN || n > OTAPW_MAX) return 0;
	if (k == 1) {
		for (i = 0; i < OTAPW_MAX; i++)          /* same time wherever it differs */
			diff |= (uint8_t)(STORED->pw[i] ^ (i < n ? pw[i] : 0));
		return diff == 0;
	}
	hash(STORED2->salt, pw, n, h);
	for (i = 0; i < 32; i++) diff |= (uint8_t)(STORED2->hash[i] ^ h[i]);
	return diff == 0;
}

int otapw_ok(const char *pw, int n)
{
	int i;
	if (n < OTAPW_MIN || n > OTAPW_MAX || is_default(pw, n)) return 0;
	for (i = 0; i < n; i++) if (pw[i] < 0x21 || pw[i] > 0x7E) return 0;
	return 1;
}

int otapw_set(const char *pw, int n, const uint8_t salt[16])
{
	otapw2_t c;
	if (!otapw_ok(pw, n)) return 0;
	memset(&c, 0, sizeof(c));
	c.magic = OTAPW_MAGIC2;
	memcpy(c.salt, salt, 16);
	hash(c.salt, pw, n, c.hash);
	c.crc = crc32((const uint8_t *)&c, sizeof(c) - 4);
	nvm_program(OTAPW_BASE, (const uint8_t *)&c, sizeof(c));
	mb_log("auth: password saved");
	return otapw_check(pw, n);
}
