#include <string.h>
#include "apikey.h"
#include "flash_map.h"
#include "nvm.h"

#define AK_MAGIC 0x4B504131u                /* "1APK" */
typedef struct { uint32_t magic; uint8_t key[32]; uint32_t crc; } akrow_t;

static const akrow_t *row(void) { return (const akrow_t *)APIKEY_BASE; }

const uint8_t *apikey_get(void)
{
	const akrow_t *r = row();
	return r->magic == AK_MAGIC && r->crc == crc32((const uint8_t *)r, sizeof(*r) - 4) ? r->key : 0;
}

int apikey_set(const uint8_t key[32])
{
	akrow_t r;
	if (!key) { nvm_erase_row(APIKEY_BASE); return !apikey_get(); }
	r.magic = AK_MAGIC;
	memcpy(r.key, key, 32);
	r.crc = crc32((const uint8_t *)&r, sizeof(r) - 4);
	nvm_program(APIKEY_BASE, (const uint8_t *)&r, sizeof(r));
	return apikey_get() && !memcmp(apikey_get(), key, 32);
}

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

int apikey_b64(char out[45])
{
	const uint8_t *k = apikey_get();
	int i, o = 0;
	if (!k) { out[0] = 0; return 0; }
	for (i = 0; i < 33; i += 3) {
		uint32_t v = (uint32_t)k[i] << 16 | (i + 1 < 32 ? (uint32_t)k[i + 1] << 8 : 0) | (i + 2 < 32 ? k[i + 2] : 0);
		out[o++] = B64[v >> 18 & 63]; out[o++] = B64[v >> 12 & 63];
		out[o++] = i + 1 < 32 ? B64[v >> 6 & 63] : '=';
		out[o++] = i + 2 < 32 ? B64[v & 63] : '=';
	}
	out[o] = 0;
	return 1;
}

int apikey_from_b64(const char *s, int n, uint8_t key[32])
{
	uint32_t v = 0;
	int i, bits = 0, o = 0;
	if (n != 44 || s[43] != '=' || s[42] == '=') return 0;
	for (i = 0; i < 43; i++) {
		const char *p = memchr(B64, s[i], 64);
		if (!p || !s[i]) return 0;
		v = v << 6 | (uint32_t)(p - B64); bits += 6;
		if (bits >= 8) { bits -= 8; if (o < 32) key[o++] = (uint8_t)(v >> bits); }
	}
	return o == 32;
}
