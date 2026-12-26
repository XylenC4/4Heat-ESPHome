#include <string.h>
#include "scanlog.h"
#include "stove.h"
#include "nvm.h"
#include "samd21_regs.h"
#include "flash_map.h"
#include "portal.h"

/* The list is written from the end of the staging area downwards, an upload
   from the start upwards: the list survives every upload that does not reach
   it. Header in the last row, below it the rows of entries; within a row they
   ascend. Change the magic with the format or the ranges in stove_link.c: the
   new firmware then discovers again. */
#define SL_MAGIC 0x324C4353u              /* "SCL2" */
typedef struct { uint16_t k; uint8_t v[6]; } pack_t;   /* letter bit | id - 20000; 12 characters of 4 bits */
#define PER_ROW  (FLASH_ROW_SZ / sizeof(pack_t))
#define HDR_ADDR (STAGE_BASE + STAGE_MAX - FLASH_ROW_SZ)
#define SL_MAX   ((STAGE_MAX / FLASH_ROW_SZ - 1u) * PER_ROW)
#define ROW_ADDR(i) (HDR_ADDR - ((i) / PER_ROW + 1u) * FLASH_ROW_SZ)
#define ENTRY(i) ((const pack_t *)ROW_ADDR(i) + (i) % PER_ROW)

typedef struct { uint32_t magic, count, check; } slhdr_t;

static pack_t    s_row[PER_ROW];
static uint32_t  s_n;                     /* entries added */
static uint32_t  s_flushed;               /* of these in flash */
static uint8_t   s_active;

static const char CH[] = "0123456789- .+??";      /* other characters become '?' */

static uint8_t nib(char c)
{
	uint8_t i;
	if (c >= '0' && c <= '9') return (uint8_t)(c - '0');
	for (i = 10; i < 14; i++) if (CH[i] == c) return i;
	return 14;
}

static uint32_t unpack(uint16_t k) { return DP_KEY(k & 0x8000u ? 'J' : 'B', (k & 0x7FFFu) + 20000u); }

void scanlog_init(void)
{
	const slhdr_t *h = (const slhdr_t *)HDR_ADDR;
	s_flushed = (h->magic == SL_MAGIC && h->count <= SL_MAX && h->check == ~h->count) ? h->count : 0;
}

void scanlog_begin(void)
{
	s_active = 0;
	if (portal_ota_busy()) return;        /* would damage the upload: no list this time */
	nvm_erase_row(HDR_ADDR);              /* no valid list until the end */
	s_n = s_flushed = 0;
	s_active = 1;
}

static void flush(void)
{
	uint32_t n = s_n - s_flushed;
	if (!n) return;
	nvm_program(ROW_ADDR(s_flushed), (const uint8_t *)s_row, n * sizeof(pack_t));
	s_flushed = s_n;
}

void scanlog_add(uint32_t key, const char *val12)
{
	pack_t *e;
	uint32_t id = DP_ID(key) - 20000u;
	int i;
	if (!s_active || s_n >= SL_MAX || id > 0x7FFFu || portal_ota_busy()) return;
	e = &s_row[s_n % PER_ROW];
	e->k = (uint16_t)(id | (DP_LETTER(key) == 'J' ? 0x8000u : 0u));
	for (i = 0; i < 6; i++) e->v[i] = (uint8_t)(nib(val12[2*i]) << 4 | nib(val12[2*i+1]));
	if (++s_n % PER_ROW == 0) flush();
}

int scanlog_end(void)
{
	slhdr_t h;
	if (!s_active) return 0;
	flush();
	h.magic = SL_MAGIC; h.count = s_n; h.check = ~s_n;
	nvm_program(HDR_ADDR, (const uint8_t *)&h, sizeof(h));
	s_active = 0;
	return 1;
}

void scanlog_upload(uint32_t len)
{
	if (s_active) { s_active = 0; s_flushed = 0; return; }     /* unfinished: no header yet */
	if (!s_flushed || STAGE_BASE + len <= ROW_ADDR(s_flushed - 1u)) return;
	nvm_erase_row(HDR_ADDR);
	s_flushed = 0;
}

uint32_t scanlog_count(void) { return s_flushed; }
uint32_t scanlog_key(uint32_t i) { return unpack(ENTRY(i)->k); }

scanent_t scanlog_get(uint32_t i)
{
	const pack_t *p = ENTRY(i);
	scanent_t e;
	int k;
	e.key = unpack(p->k);
	for (k = 0; k < 6; k++) { e.val[2*k] = CH[p->v[k] >> 4]; e.val[2*k+1] = CH[p->v[k] & 15u]; }
	return e;
}

int32_t scanlog_find(uint32_t key)
{
	int32_t lo = 0, hi = (int32_t)s_flushed - 1;
	if (s_active) return -1;                  /* discovery running */
	while (lo <= hi) {
		int32_t m = (lo + hi) / 2;
		uint32_t k = scanlog_key((uint32_t)m);
		if (k == key) return m;
		if (k < key) lo = m + 1; else hi = m - 1;
	}
	return -1;
}
