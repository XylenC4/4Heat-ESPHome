#include <string.h>
#include "probe.h"
#include "flash_map.h"
#include "slot.h"
#include "nvm.h"
#include "wdt.h"

#define PE_MAGIC 0xA6u
#define PER_ROW  (256u / sizeof(probeent_t))
#define PROBE_MAX ((ota_slot_max() / 256u - 1u) * PER_ROW)    /* last row stays erased: the end mark */

extern int ota_own_slot(void);
extern int portal_ota_busy(void);

uint8_t  g_probe_on;
uint32_t g_probe_done, g_probe_total;
char     g_probe_letters[sizeof(PROBE_ALLOWED)] = PROBE_DEFAULT;
uint32_t g_probe_from, g_probe_to = PROBE_PATTERN;

static probeent_t s_row[256 / sizeof(probeent_t)];
static uint32_t   s_n;              /* entries written or in s_row */
static uint32_t   s_sn;
static uint8_t    s_snkind;
static probeent_t s_cur;            /* the entry answers are merged into */
static uint8_t    s_has;

uint32_t probe_area(void) { return SLOT_ADDR(!ota_own_slot()); }

void probe_init(void)
{
	const probeent_t *e = (const probeent_t *)probe_area();
	slotrec_t r;
	s_n = 0; s_has = 0; s_snkind = 0;
	slot_load(&r);
	if (r.valid >> !ota_own_slot() & 1u) return;   /* a firmware there, not probe data */
	while (s_n < PROBE_MAX && e[s_n].magic == PE_MAGIC) s_n++;
	if (s_n) s_snkind = 1;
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
	s_n = 0; s_has = 0; s_sn = 0; s_snkind = 1;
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

/* ---------------- listen mode ---------------- */
#define SN_PER_ROW (256u / sizeof(sniffent_t))
#define SN_MAX     ((ota_slot_max() / 256u - 1u) * SN_PER_ROW - 1u)

uint8_t  g_sniff_on;
uint32_t g_sniff_baud;
static uint32_t s_last;                     /* time of the last byte; s_sn = entries incl. header,
                                               s_snkind = what the area holds: 0 unknown, 1 probe, 2 listen */
#define SROW ((sniffent_t *)(void *)s_row)

uint32_t sniff_max(void) { return SN_MAX; }

int sniff_begin(uint32_t baud)
{
	slotrec_t r;
	int other = !ota_own_slot();
	if (portal_ota_busy()) return 0;
	g_probe_on = 0;
	slot_load(&r);
	if (r.valid >> other & 1u) { r.valid &= (uint8_t)~(1u << other); slot_save(&r); }
	nvm_erase_row(probe_area());
	s_n = 0; s_has = 0;                       /* the probe answers are gone */
	SROW[0].dt = (uint16_t)(baud / 100u); SROW[0].c = 0; SROW[0].f = SN_HEAD;
	s_sn = 1; s_last = 0xFFFFFFFFu;
	g_sniff_baud = baud;
	g_sniff_on = 1; s_snkind = 2;
	return 1;
}

static void sn_write(uint32_t first, uint32_t k)
{
	uint32_t a = probe_area() + first * sizeof(sniffent_t);
	nvm_program(a, (const uint8_t *)s_row, k * sizeof(sniffent_t));
	nvm_erase_row(a + 256u);
	wdt_kick();
}

void sniff_add(uint8_t c, uint8_t f, uint32_t now)
{
	sniffent_t *e;
	uint32_t dt;
	if (!g_sniff_on || s_sn > SN_MAX) return;
	if (portal_ota_busy()) { g_sniff_on = 0; return; }
	dt = s_last == 0xFFFFFFFFu ? 0u : now - s_last;
	s_last = now;
	e = &SROW[s_sn % SN_PER_ROW];
	e->dt = (uint16_t)(dt > 0xFFFFu ? 0xFFFFu : dt); e->c = c; e->f = f;
	if (++s_sn % SN_PER_ROW == 0) sn_write(s_sn - SN_PER_ROW, SN_PER_ROW);
}

void sniff_end(void)
{
	if (g_sniff_on && s_sn % SN_PER_ROW) sn_write(s_sn - s_sn % SN_PER_ROW, s_sn % SN_PER_ROW);
	g_sniff_on = 0;
}

static void sn_scan(void)                    /* after a restart: what is in the area? */
{
	const sniffent_t *e = (const sniffent_t *)probe_area();
	slotrec_t r;
	if (s_snkind) return;
	s_snkind = 1;
	slot_load(&r);
	if (r.valid >> !ota_own_slot() & 1u) { s_sn = 0; return; }
	if (e[0].f != SN_HEAD || e[0].c) { s_sn = 0; return; }
	g_sniff_baud = e[0].dt * 100u;
	s_sn = 1;
	while (s_sn <= SN_MAX && e[s_sn].f != 0xFFu) s_sn++;
	s_snkind = 2;
}

uint32_t sniff_count(void)
{
	if (!g_sniff_on) sn_scan();
	return s_snkind == 2 && s_sn ? s_sn - 1u : 0u;
}

sniffent_t sniff_get(uint32_t i)
{
	sniffent_t e;
	i++;                                      /* entry 0 is the header */
	if (g_sniff_on && i >= s_sn - s_sn % SN_PER_ROW) e = SROW[i % SN_PER_ROW];
	else memcpy(&e, (const void *)(probe_area() + i * sizeof(sniffent_t)), sizeof(e));
	return e;
}
