#include <string.h>
#include "scanlog.h"
#include "stove.h"
#include "nvm.h"
#include "samd21_regs.h"
#include "flash_map.h"
#include "portal.h"

/* Two streams in the area: the keys (2 bytes each) from the end downwards,
   header in the last row, within a row ascending; the values that are not all
   '0' (key + 12 characters of 4 bits, 8 bytes) from the start upwards, in the
   same order. Most answers are 0, so a discovery of 5200 answers takes about
   13 KB. Written page by page (64 bytes), a row is erased when its first page
   is written. Change the magic with the format or the ranges in stove_link.c:
   the new firmware then discovers again. */
#define SL_MAGIC 0x334C4353u              /* "SCL3" */
typedef struct { uint16_t k; uint8_t v[6]; } pack_t;   /* letter bit | id - 20000; 12 characters of 4 bits */
#define K_PAGE   (FLASH_PAGE_SZ / 2u)     /* keys per page */
#define V_PAGE   (FLASH_PAGE_SZ / sizeof(pack_t))
#define K_ROW    (FLASH_ROW_SZ / 2u)
#define HDR_ADDR (SCAN_END - FLASH_ROW_SZ)
#define ROWS     ((SCAN_END - SCAN_BASE) / FLASH_ROW_SZ - 1u)
#define KROW_ADDR(i) (HDR_ADDR - ((i) / K_ROW + 1u) * FLASH_ROW_SZ)
#define KEY(i)   (((const uint16_t *)KROW_ADDR(i))[(i) % K_ROW])
#define VAL(j)   ((const pack_t *)SCAN_BASE + (j))

typedef struct { uint32_t magic, count, nval, check; } slhdr_t;

static uint32_t  s_kp[K_PAGE / 2];        /* page buffers (word aligned) */
static uint32_t  s_vp[V_PAGE * 2];
static uint32_t  s_n, s_nv;               /* keys, values added */
static uint32_t  s_kf, s_vf;              /* of these in flash */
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
static uint32_t rows_for(uint32_t nk, uint32_t nv) { return (nk + K_ROW - 1u) / K_ROW + (nv * sizeof(pack_t) + FLASH_ROW_SZ - 1u) / FLASH_ROW_SZ; }

void scanlog_init(void)
{
	const slhdr_t *h = (const slhdr_t *)HDR_ADDR;
	s_kf = s_vf = 0;
	if (h->magic == SL_MAGIC && h->check == ~(h->count ^ h->nval) && rows_for(h->count, h->nval) <= ROWS) {
		s_kf = h->count; s_vf = h->nval;
	}
}

void scanlog_begin(void)
{
	s_active = 0;
	if (portal_ota_busy()) return;        /* would damage the upload: no list this time */
	nvm_erase_row(HDR_ADDR);              /* no valid list until the end */
	s_n = s_nv = s_kf = s_vf = 0;
	s_active = 1;
}

/* the page being filled, 0xFF-padded; a row is erased before its first page */
static void put_page(uint32_t addr, uint32_t *buf, uint32_t used)
{
	uint8_t *b = (uint8_t *)buf;
	while (used < FLASH_PAGE_SZ) b[used++] = 0xFF;
	if (!(addr & (FLASH_ROW_SZ - 1u))) nvm_erase_row(addr);
	nvm_write_page(addr, buf);
}

/* each page is written once: when full, or the last one at the end */
static void flush_k(void)
{
	if (s_n == s_kf) return;
	put_page((uint32_t)(uintptr_t)&KEY(s_kf), s_kp, (s_n - s_kf) * 2u);
	s_kf = s_n;
}

static void flush_v(void)
{
	if (s_nv == s_vf) return;
	put_page((uint32_t)(uintptr_t)VAL(s_vf), s_vp, (s_nv - s_vf) * (uint32_t)sizeof(pack_t));
	s_vf = s_nv;
}

void scanlog_add(uint32_t key, const char *val12)
{
	pack_t e;
	uint32_t id = DP_ID(key) - 20000u, any = 0;
	int i;
	if (!s_active || id > 0x7FFFu || portal_ota_busy()) return;
	e.k = (uint16_t)(id | (DP_LETTER(key) == 'J' ? 0x8000u : 0u));
	for (i = 0; i < 6; i++) { e.v[i] = (uint8_t)(nib(val12[2*i]) << 4 | nib(val12[2*i+1])); any |= e.v[i]; }
	if (rows_for(s_n + 1u, s_nv + (any != 0)) > ROWS) return;   /* full */
	((uint16_t *)s_kp)[s_n % K_PAGE] = e.k;
	if (any) {
		memcpy((pack_t *)s_vp + s_nv % V_PAGE, &e, sizeof(e));
		if (++s_nv % V_PAGE == 0) flush_v();
	}
	if (++s_n % K_PAGE == 0) flush_k();
}

int scanlog_end(void)
{
	slhdr_t h;
	if (!s_active) return 0;
	flush_k(); flush_v();
	h.magic = SL_MAGIC; h.count = s_n; h.nval = s_nv; h.check = ~(s_n ^ s_nv);
	nvm_program(HDR_ADDR, (const uint8_t *)&h, sizeof(h));
	s_active = 0;
	return 1;
}

void scanlog_upload(uint32_t end)
{
	if (s_active) { s_active = 0; s_kf = s_vf = 0; return; }     /* unfinished: no header yet */
	if (!s_kf || end <= SCAN_BASE) return;   /* only the old staging area reaches it */
	nvm_erase_row(HDR_ADDR);
	s_kf = s_vf = 0;
}

uint32_t scanlog_count(void) { return s_kf; }
uint32_t scanlog_key(uint32_t i) { return unpack(KEY(i)); }

scanent_t scanlog_get(uint32_t i)
{
	uint16_t k = KEY(i);
	int32_t lo = 0, hi = (int32_t)s_vf - 1;
	scanent_t e;
	int n;
	e.key = unpack(k);
	memset(e.val, '0', sizeof(e.val));
	const pack_t *p = 0;
	while (lo <= hi) {                    /* values are in key order too */
		int32_t m = (lo + hi) / 2;
		if (VAL(m)->k == k) { p = VAL(m); break; }
		if (VAL(m)->k < k) lo = m + 1; else hi = m - 1;
	}
	for (n = 0; !p && n < (int)(s_nv - s_vf); n++)   /* discovery running: not yet in flash */
		if (((const pack_t *)s_vp)[n].k == k) p = (const pack_t *)s_vp + n;
	if (p) for (n = 0; n < 6; n++) { e.val[2*n] = CH[p->v[n] >> 4]; e.val[2*n+1] = CH[p->v[n] & 15u]; }
	return e;
}

int32_t scanlog_find(uint32_t key)
{
	int32_t lo = 0, hi = (int32_t)s_kf - 1;
	if (s_active) return -1;                  /* discovery running */
	while (lo <= hi) {
		int32_t m = (lo + hi) / 2;
		uint32_t k = scanlog_key((uint32_t)m);
		if (k == key) return m;
		if (k < key) lo = m + 1; else hi = m - 1;
	}
	return -1;
}
