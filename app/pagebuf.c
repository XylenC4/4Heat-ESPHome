#include <string.h>
#include "pagebuf.h"
#include "auth.h"

static uint8_t  s_b[PB_BYTES];
static uint32_t s_h, s_t;          /* byte offsets, only growing: next write, oldest record kept */
static uint32_t s_n, s_ack;        /* records added, oldest kept */
static uint32_t s_gen, s_at;
static uint32_t s_cs, s_co;        /* last record looked up and its offset: the page reads in order */
static uint8_t  s_kind, s_done;

void pagebuf_begin(uint8_t kind, uint32_t ms)
{
	uint8_t r[16];
	auth_random(r);
	memcpy(&s_gen, r, 4);
	if (!s_gen) s_gen = 1;
	s_h = s_t = s_n = s_ack = s_cs = s_co = 0;
	s_done = 0; s_kind = kind; s_at = ms;
}

uint8_t pagebuf_kind(void) { return s_kind; }
int pagebuf_room(uint32_t len) { return len && len < 256u && s_h - s_t + 1u + len <= PB_BYTES; }

int pagebuf_add(const void *p, uint32_t len)
{
	const uint8_t *q = (const uint8_t *)p;
	uint32_t i;
	if (!pagebuf_room(len)) return 0;
	s_b[s_h++ % PB_BYTES] = (uint8_t)len;
	for (i = 0; i < len; i++) s_b[s_h++ % PB_BYTES] = q[i];
	s_n++;
	return 1;
}

static uint32_t off_of(uint32_t seq)            /* ack <= seq <= n */
{
	if (s_cs < s_ack || s_cs > seq) { s_cs = s_ack; s_co = s_t; }
	while (s_cs < seq) { s_co += 1u + s_b[s_co % PB_BYTES]; s_cs++; }
	return s_co;
}

void pagebuf_ack(uint8_t kind, uint32_t from, uint32_t ms)
{
	if (kind != s_kind) return;
	s_at = ms;
	if (from > s_n) from = s_n;
	if (from > s_ack) { s_t = off_of(from); s_ack = from; }
}

uint32_t pagebuf_get(uint32_t seq, void *out, uint32_t max)
{
	uint8_t *q = (uint8_t *)out;
	uint32_t o, len, i;
	if (seq < s_ack || seq >= s_n) return 0;
	o = off_of(seq);
	len = s_b[o % PB_BYTES];
	for (i = 0; i < len && i < max; i++) q[i] = s_b[(o + 1u + i) % PB_BYTES];
	return len;
}

void     pagebuf_end(void) { s_done = 1; }
int      pagebuf_done(void) { return s_done; }
uint32_t pagebuf_gen(void) { return s_gen; }
uint32_t pagebuf_first(void) { return s_ack; }
uint32_t pagebuf_next(void) { return s_n; }
uint32_t pagebuf_asked_at(void) { return s_at; }
