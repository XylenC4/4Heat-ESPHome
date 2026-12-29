#include <string.h>
#include "probe.h"
#include "pagebuf.h"

#define PREC 29u                     /* bytes of an entry in the page buffer */

uint8_t  g_probe_on;
uint32_t g_probe_done, g_probe_total;
char     g_probe_letters[sizeof(PROBE_ALLOWED)] = PROBE_DEFAULT;
uint32_t g_probe_from, g_probe_to = PROBE_PATTERN;

static probeent_t s_cur;            /* the entry answers are merged into */
static uint8_t    s_has;

int probe_begin(const char *l, int n, uint32_t from, uint32_t to, uint32_t ms)
{
	int i, k = 0;
	char w[sizeof(PROBE_ALLOWED)];
	for (i = 0; i < n && k < (int)sizeof(w) - 1; i++) {      /* allowed letters, each once */
		if (!strchr(PROBE_ALLOWED, l[i]) || !l[i]) return -1;
		if (!memchr(w, l[i], (size_t)k)) w[k++] = l[i];
	}
	if (!k) return -1;
	if (to != PROBE_PATTERN && (to < from || to > 99999u || to - from >= PROBE_RANGE_MAX)) return -1;
	w[k] = 0;
	memcpy(g_probe_letters, w, (size_t)k + 1u);
	g_sniff_on = 0;
	pagebuf_begin(PB_PROBE, ms);
	s_has = 0;
	g_probe_done = 0;
	g_probe_from = from; g_probe_to = to;
	g_probe_total = (uint32_t)k * (to != PROBE_PATTERN ? to - from + 1u : PROBE_BLOCKS * PROBE_PER);
	g_probe_on = 1;
	return 1;
}

/* room for two: an answer may close the entry before and, at the end, its own */
int probe_room(void) { return pagebuf_kind() == PB_PROBE && pagebuf_room(2u * (PREC + 1u)); }

static void put(void)                           /* s_cur goes to the page */
{
	uint8_t b[PREC];
	if (!s_has || pagebuf_kind() != PB_PROBE) return;
	b[0] = s_cur.q; memcpy(b + 1, &s_cur.n, 2); memcpy(b + 3, &s_cur.id, 4); memcpy(b + 7, &s_cur.last, 4);
	memcpy(b + 11, s_cur.raw, 18);
	pagebuf_add(b, PREC);
	s_has = 0;
}

int probe_entry(uint32_t seq, probeent_t *e)
{
	uint8_t b[PREC];
	if (pagebuf_kind() != PB_PROBE || pagebuf_get(seq, b, PREC) != PREC) return 0;
	e->q = b[0]; memcpy(&e->n, b + 1, 2); memcpy(&e->id, b + 3, 4); memcpy(&e->last, b + 7, 4);
	memcpy(e->raw, b + 11, 18);
	return 1;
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
	if (!g_probe_on) return;
	if (s_has && s_cur.q == (uint8_t)q && s_cur.n < 0xFFFFu &&
	    (echo(&s_cur, s_cur.last, (const uint8_t *)s_cur.raw) && echo(&s_cur, id, raw)
	         ? !memcmp(s_cur.raw + 6, raw + 6, 12) : !memcmp(s_cur.raw, raw, 18))) {
		s_cur.n++; s_cur.last = id;            /* the same answer again */
		memcpy(s_cur.raw, raw, 18);            /* keeps the last echoed ID */
		return;
	}
	put();
	s_cur.q = (uint8_t)q; s_cur.n = 1;
	s_cur.id = id; s_cur.last = id;
	memcpy(s_cur.raw, raw, 18);
	s_has = 1;
}

void probe_end(void)
{
	if (g_probe_on) { put(); pagebuf_end(); }
	g_probe_on = 0;
}

/* ---------------- listen mode ---------------- */
uint8_t  g_sniff_on;
uint32_t g_sniff_baud, g_sniff_bytes, g_sniff_lost;
static sniffent_t s_sb;              /* the burst being collected (s_sb.n bytes) */
static uint32_t   s_t0, s_last, s_gap;
static uint8_t    s_lostf;

void sniff_begin(uint32_t baud, uint32_t ms)
{
	g_probe_on = 0;
	pagebuf_begin(PB_SNIFF, ms);
	s_sb.n = 0; s_lostf = 0;
	s_t0 = ms; s_last = ms;
	s_gap = 30000u / baud + 2u;               /* 3 byte times in ms */
	g_sniff_baud = baud; g_sniff_bytes = 0; g_sniff_lost = 0;
	g_sniff_on = 1;
}

static void flush(void)
{
	uint8_t b[6 + SN_MAXB];
	if (!s_sb.n) return;
	memcpy(b, &s_sb.ms, 4); b[4] = s_sb.f; memcpy(b + 5, s_sb.c, s_sb.n);
	if (pagebuf_kind() != PB_SNIFF || !pagebuf_add(b, 5u + s_sb.n)) { g_sniff_lost += s_sb.n; s_lostf = SN_LOST; }
	s_sb.n = 0;
}

void sniff_add(uint8_t c, uint8_t f, uint32_t now)
{
	if (!g_sniff_on) return;
	if (s_sb.n && ((s_sb.f & SN_ERR) || f || s_sb.n >= SN_MAXB || now - s_last > s_gap)) flush();
	if (!s_sb.n) { s_sb.ms = now - s_t0; s_sb.f = s_lostf; s_lostf = 0; }
	s_sb.f |= f;
	s_sb.c[s_sb.n++] = c;
	s_last = now;
	g_sniff_bytes++;
}

void sniff_tick(uint32_t now)
{
	if (g_sniff_on && s_sb.n && now - s_last > s_gap) flush();
}

void sniff_end(void)
{
	if (g_sniff_on) { flush(); pagebuf_end(); }
	g_sniff_on = 0;
}

int sniff_entry(uint32_t seq, sniffent_t *e)
{
	uint8_t b[6 + SN_MAXB];
	uint32_t n;
	if (pagebuf_kind() != PB_SNIFF || (n = pagebuf_get(seq, b, sizeof(b))) < 6u) return 0;
	memcpy(&e->ms, b, 4); e->f = b[4]; e->n = (uint8_t)(n - 5u);
	memcpy(e->c, b + 5, e->n);
	return 1;
}
