#include <string.h>
#include "scanlog.h"
#include "nvm.h"
#include "flash_map.h"
#include "samd21_regs.h"
#include "portal.h"

#define SL_MAGIC 0x314C4353u              /* "SCL1" */
#define PER_ROW  (FLASH_ROW_SZ / sizeof(scanent_t))
#define SL_MAX   ((STAGE_MAX - FLASH_ROW_SZ) / sizeof(scanent_t))
#define ENTRIES  ((const scanent_t *)(STAGE_BASE + FLASH_ROW_SZ))   /* row 0 = header */

typedef struct { uint32_t magic, count, check; } slhdr_t;

static scanent_t s_row[PER_ROW];
static uint32_t  s_n;                     /* entries added */
static uint32_t  s_flushed;               /* of these in flash */
static uint8_t   s_active;

void scanlog_init(void)
{
	const slhdr_t *h = (const slhdr_t *)STAGE_BASE;
	s_flushed = (h->magic == SL_MAGIC && h->count <= SL_MAX && h->check == ~h->count) ? h->count : 0;
}

void scanlog_begin(void)
{
	s_active = 0;
	if (portal_ota_busy()) return;        /* would damage the upload: no list this time */
	nvm_erase_row(STAGE_BASE);            /* no valid list until the end */
	s_n = s_flushed = 0;
	s_active = 1;
}

static void flush(void)
{
	uint32_t n = s_n - s_flushed;
	if (!n) return;
	nvm_program((uint32_t)&ENTRIES[s_flushed], (const uint8_t *)s_row, n * sizeof(scanent_t));
	s_flushed = s_n;
}

void scanlog_add(uint32_t key, const char *val12)
{
	scanent_t *e;
	if (!s_active || s_n >= SL_MAX || portal_ota_busy()) return;
	e = &s_row[s_n % PER_ROW];
	e->key = key;
	memcpy(e->val, val12, sizeof(e->val));
	if (++s_n % PER_ROW == 0) flush();
}

int scanlog_end(void)
{
	slhdr_t h;
	if (!s_active) return 0;
	flush();
	h.magic = SL_MAGIC; h.count = s_n; h.check = ~s_n;
	nvm_program(STAGE_BASE, (const uint8_t *)&h, sizeof(h));
	s_active = 0;
	return 1;
}

void scanlog_abort(void) { s_active = 0; s_flushed = 0; }

uint32_t scanlog_count(void) { return s_flushed; }
const scanent_t *scanlog_get(uint32_t i) { return &ENTRIES[i]; }

int32_t scanlog_find(uint32_t key)
{
	int32_t lo = 0, hi = (int32_t)s_flushed - 1;
	if (s_active) return -1;                  /* discovery running */
	while (lo <= hi) {
		int32_t m = (lo + hi) / 2;
		if (ENTRIES[m].key == key) return m;
		if (ENTRIES[m].key < key) lo = m + 1; else hi = m - 1;
	}
	return -1;
}
