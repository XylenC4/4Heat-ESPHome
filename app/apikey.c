#include <string.h>
#include "apikey.h"
#include "flash_map.h"
#include "nvm.h"

#define AK_MAGIC 0x4B504132u                /* "2APK" */
#define AK_KEY   1u                         /* flags: a key is set */
#define AK_WEBOFF 2u                        /*        web interface off (by HA) */
#define AK_PAIRED 4u                        /*        HA has connected once */
typedef struct { uint32_t magic, flags; uint8_t key[32]; uint32_t crc; } akrow_t;

static const akrow_t *row(void)
{
	const akrow_t *r = (const akrow_t *)APIKEY_BASE;
	return r->magic == AK_MAGIC && r->crc == crc32((const uint8_t *)r, sizeof(*r) - 4) ? r : 0;
}

static int save(const uint8_t *key, uint32_t flags)
{
	akrow_t r;
	if (!flags) { nvm_erase_row(APIKEY_BASE); return !row(); }
	memset(&r, 0, sizeof(r));
	r.magic = AK_MAGIC; r.flags = flags;
	if (key) memcpy(r.key, key, 32);
	r.crc = crc32((const uint8_t *)&r, sizeof(r) - 4);
	nvm_program(APIKEY_BASE, (const uint8_t *)&r, sizeof(r));
	return row() && !memcmp(row(), &r, sizeof(r));
}

const uint8_t *apikey_get(void)
{
	const akrow_t *r = row();
	return r && (r->flags & AK_KEY) ? r->key : 0;
}

int apikey_set(const uint8_t key[32])
{
	const akrow_t *r = row();
	uint32_t f = (r ? r->flags & ~AK_KEY : 0) | (key ? AK_KEY : 0);
	return save(key, f);
}

static int flag(uint32_t f) { const akrow_t *r = row(); return r && (r->flags & f); }

static int set_flag(uint32_t f, int on)
{
	const akrow_t *r = row();
	uint32_t was = r ? r->flags : 0, now = on ? was | f : was & ~f;
	if (now == was) return 1;
	return save(apikey_get(), now);
}

int web_off(void)        { return flag(AK_WEBOFF); }
int web_set(int on)      { return set_flag(AK_WEBOFF, !on); }
int web_paired(void)     { return flag(AK_PAIRED); }
void web_set_paired(void){ set_flag(AK_PAIRED, 1); }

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
