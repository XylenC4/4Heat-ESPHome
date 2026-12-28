#include <string.h>
#include "probe.h"
#include "flash_map.h"
#include "slot.h"
#include "nvm.h"
#include "wdt.h"

#define PE_MAGIC 0xA6u
#define PER_ROW  (256u / sizeof(probeent_t))
#define PROBE_MAX ((APP_MAX / 256u - 1u) * PER_ROW)    /* last row stays erased: the end mark */

extern int ota_own_slot(void);
extern int portal_ota_busy(void);

uint8_t  g_probe_on;
uint32_t g_probe_done, g_probe_total;
char     g_probe_letters[sizeof(PROBE_ALLOWED)] = PROBE_DEFAULT;
uint32_t g_probe_from, g_probe_to = PROBE_PATTERN;

static probeent_t s_row[256 / sizeof(probeent_t)];
static uint32_t   s_n;              /* entries written or in s_row */
static probeent_t s_cur;            /* the entry answers are merged into */
static uint8_t    s_has;

uint32_t probe_area(void) { return SLOT_ADDR(!ota_own_slot()); }

void probe_init(void)
{
	const probeent_t *e = (const probeent_t *)probe_area();
	slotrec_t r;
	s_n = 0; s_has = 0;
	slot_load(&r);
	if (r.valid >> !ota_own_slot() & 1u) return;   /* a firmware there, not probe data */
	while (s_n < PROBE_MAX && e[s_n].magic == PE_MAGIC) s_n++;
}

int probe_begin(const char *l, int n, uint32_t from, uint32_t to)
{
	slotrec_t r;
	int other = !ota_own_slot(), i, k = 0;
	char w[sizeof(PROBE_ALLOWED)];
	if (portal_ota_busy()) return 0;
	for (i = 0; i < n && k < (int)sizeof(w) - 1; i++) {      /* allowed letters, each once */
		if (!strchr(PROBE_ALLOWED, l[i]) || !l[i]) return -1;
		if (!memchr(w, l[i], (size_t)k)) w[k++] = l[i];
	}
	if (!k) return -1;
	if (to != PROBE_PATTERN && (to < from || to > 99999u || to - from >= PROBE_RANGE_MAX)) return -1;
	w[k] = 0;
	memcpy(g_probe_letters, w, (size_t)k + 1u);
	slot_load(&r);
	if (r.valid >> other & 1u) {           /* 5 presses must not start probe data */
		r.valid &= (uint8_t)~(1u << other);
		slot_save(&r);
	}
	nvm_erase_row(probe_area());
	s_n = 0; s_has = 0;
	g_probe_done = 0;
	g_probe_from = from; g_probe_to = to;
	g_probe_total = (uint32_t)k * (to != PROBE_PATTERN ? to - from + 1u : PROBE_BLOCKS * PROBE_PER);
	g_probe_on = 1;
	return 1;
}

static void write_row(uint32_t first, uint32_t k)     /* entries first .. first+k-1 from s_row */
{
	uint32_t a = probe_area() + first * sizeof(probeent_t);
	nvm_program(a, (const uint8_t *)s_row, k * sizeof(probeent_t));   /* erases its row first */
	nvm_erase_row(a + 256u);                    /* the next row erased: the end stays marked */
	wdt_kick();
}

static void put(void)                           /* s_cur becomes an entry */
{
	if (!s_has || s_n >= PROBE_MAX) return;
	s_row[s_n % PER_ROW] = s_cur;
	s_has = 0;
	if (++s_n % PER_ROW == 0) write_row(s_n - PER_ROW, PER_ROW);
}

static int echo(const probeent_t *e, uint32_t id, const uint8_t *raw)   /* letter+1, same ID */
{
	uint32_t x = 0; int k;
	if (raw[0] != (uint8_t)(e->q + 1)) return 0;
	for (k = 1; k < 6; k++) { if (raw[k] < '0' || raw[k] > '9') return 0; x = x * 10u + (raw[k] - '0'); }
	return x == id;
}

void probe_add(char q, uint32_t id, const uint8_t *raw)
{
	if (!g_probe_on || s_n >= PROBE_MAX) return;
	if (portal_ota_busy()) { g_probe_on = 0; return; }     /* the upload takes the area */
	if (s_has && s_cur.q == (uint8_t)q && s_cur.n < 0xFFFFu &&
	    (echo(&s_cur, s_cur.last, (const uint8_t *)s_cur.raw) && echo(&s_cur, id, raw)
	         ? !memcmp(s_cur.raw + 6, raw + 6, 12) : !memcmp(s_cur.raw, raw, 18))) {
		s_cur.n++; s_cur.last = id;            /* the same answer again */
		memcpy(s_cur.raw, raw, 18);            /* keeps the last echoed ID */
		return;
	}
	put();
	memset(&s_cur, 0xFF, sizeof(s_cur));
	s_cur.magic = PE_MAGIC; s_cur.q = (uint8_t)q; s_cur.n = 1;
	s_cur.id = id; s_cur.last = id;
	memcpy(s_cur.raw, raw, 18);
	s_has = 1;
}

void probe_end(void)
{
	if (g_probe_on) {
		put();
		if (s_n % PER_ROW) write_row(s_n - s_n % PER_ROW, s_n % PER_ROW);
	}
	g_probe_on = 0;
}

uint32_t probe_count(void) { return s_n + (g_probe_on && s_has); }

probeent_t probe_get(uint32_t i)
{
	probeent_t e;
	if (i == s_n && s_has) e = s_cur;                                     /* being merged */
	else if (g_probe_on && i >= s_n - s_n % PER_ROW) e = s_row[i % PER_ROW];   /* not written yet */
	else memcpy(&e, (const void *)(probe_area() + i * sizeof(probeent_t)), sizeof(e));
	return e;
}
