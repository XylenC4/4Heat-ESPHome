#include <stdint.h>
#include <string.h>
#include "otapw.h"
#include "nvm.h"
#include "flash_map.h"
#include "dbg.h"

#define OTAPW_MAGIC 0x3157504Fu     /* "OPW1" */

typedef struct { uint32_t magic; char pw[OTAPW_MAX]; uint32_t crc; } otapw_t;   /* pw: zero padded */

#define STORED ((const otapw_t *)OTAPW_BASE)

int otapw_is_set(void)
{
	return STORED->magic == OTAPW_MAGIC &&
	       crc32((const uint8_t *)STORED, sizeof(otapw_t) - 4) == STORED->crc;
}

static int is_default(const char *pw, int n)
{
	return n == (int)sizeof(OTAPW_DEFAULT) - 1 && !memcmp(pw, OTAPW_DEFAULT, n);
}

int otapw_check(const char *pw, int n)
{
	uint8_t diff = 0;
	int i;
	if (!otapw_is_set()) return is_default(pw, n);
	if (n < OTAPW_MIN || n > OTAPW_MAX) return 0;
	for (i = 0; i < OTAPW_MAX; i++)             /* same time wherever it differs */
		diff |= (uint8_t)(STORED->pw[i] ^ (i < n ? pw[i] : 0));
	return diff == 0;
}

int otapw_set(const char *pw, int n)
{
	otapw_t c;
	int i;
	if (is_default(pw, n)) {
		if (otapw_is_set()) nvm_erase_row(OTAPW_BASE);
		mb_log("ota: default password");
		return !otapw_is_set();
	}
	if (n < OTAPW_MIN || n > OTAPW_MAX) return 0;
	for (i = 0; i < n; i++) if (pw[i] < 0x21 || pw[i] > 0x7E) return 0;
	memset(&c, 0, sizeof(c));
	c.magic = OTAPW_MAGIC;
	memcpy(c.pw, pw, n);
	c.crc = crc32((const uint8_t *)&c, sizeof(c) - 4);
	nvm_program(OTAPW_BASE, (const uint8_t *)&c, sizeof(c));
	mb_log("ota: password saved");
	return otapw_check(pw, n);
}
