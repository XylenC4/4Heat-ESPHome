#include <string.h>
#include "scanlog.h"
#include "stove.h"
#include "auth.h"

typedef struct { uint16_t k; uint8_t v[6]; } pack_t;   /* letter bit | id - 20000; 12 characters of 4 bits */
static pack_t   s_b[SB_N];
static uint32_t s_n, s_ack, s_gen, s_at;
static uint8_t  s_done;

static const char CH[] = "0123456789- .+??";      /* other characters become '?' */

static uint8_t nib(char c)
{
	uint8_t i;
	if (c >= '0' && c <= '9') return (uint8_t)(c - '0');
	for (i = 10; i < 14; i++) if (CH[i] == c) return i;
	return 14;
}

void scanlog_begin(void)
{
	uint8_t r[16];
	auth_random(r);
	memcpy(&s_gen, r, 4);
	if (!s_gen) s_gen = 1;
	s_n = s_ack = 0; s_done = 0;
}

int scanlog_room(void) { return s_n - s_ack < SB_N; }

void scanlog_add(uint32_t key, const char *val12)
{
	pack_t *e = &s_b[s_n % SB_N];
	uint32_t id = DP_ID(key) - 20000u;
	int i;
	if (!scanlog_room() || id > 0x7FFFu) return;
	e->k = (uint16_t)(id | (DP_LETTER(key) == 'J' ? 0x8000u : 0u));
	for (i = 0; i < 6; i++) e->v[i] = (uint8_t)(nib(val12[2*i]) << 4 | nib(val12[2*i+1]));
	s_n++;
}

void     scanlog_end(void) { s_done = 1; }
void     scanlog_ack(uint32_t from, uint32_t ms) { s_at = ms; if (from > s_n) from = s_n; if (from > s_ack) s_ack = from; }
uint32_t scanlog_gen(void) { return s_gen; }
uint32_t scanlog_first(void) { return s_ack; }
uint32_t scanlog_next(void) { return s_n; }
int      scanlog_done(void) { return s_done; }
uint32_t scanlog_asked_at(void) { return s_at; }

int scanlog_get(uint32_t seq, scanent_t *e)
{
	const pack_t *p;
	int k;
	if (seq < s_ack || seq >= s_n) return 0;
	p = &s_b[seq % SB_N];
	e->key = DP_KEY(p->k & 0x8000u ? 'J' : 'B', (p->k & 0x7FFFu) + 20000u);
	for (k = 0; k < 6; k++) { e->val[2*k] = CH[p->v[k] >> 4]; e->val[2*k+1] = CH[p->v[k] & 15u]; }
	return 1;
}
