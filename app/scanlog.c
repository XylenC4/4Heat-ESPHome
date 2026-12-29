#include <string.h>
#include "scanlog.h"
#include "pagebuf.h"
#include "stove.h"

/* the discovery's answers in the page buffer (pagebuf.h): 8 bytes each,
   letter bit | id - 20000, then 12 characters of 4 bits */
typedef struct { uint16_t k; uint8_t v[6]; } pack_t;

static const char CH[] = "0123456789- .+??";      /* other characters become '?' */
static uint32_t s_ms;

static uint8_t nib(char c)
{
	uint8_t i;
	if (c >= '0' && c <= '9') return (uint8_t)(c - '0');
	for (i = 10; i < 14; i++) if (CH[i] == c) return i;
	return 14;
}

static int mine(void) { return pagebuf_kind() == PB_SCAN; }

void scanlog_begin(void) { pagebuf_begin(PB_SCAN, s_ms); }
int  scanlog_room(void) { return !mine() || pagebuf_room(sizeof(pack_t)); }

void scanlog_add(uint32_t key, const char *val12)
{
	pack_t e;
	uint32_t id = DP_ID(key) - 20000u;
	int i;
	if (!mine() || id > 0x7FFFu) return;
	e.k = (uint16_t)(id | (DP_LETTER(key) == 'J' ? 0x8000u : 0u));
	for (i = 0; i < 6; i++) e.v[i] = (uint8_t)(nib(val12[2*i]) << 4 | nib(val12[2*i+1]));
	pagebuf_add(&e, sizeof(e));
}

void     scanlog_end(void) { if (mine()) pagebuf_end(); }
void     scanlog_ack(uint32_t from, uint32_t ms) { s_ms = ms; pagebuf_ack(PB_SCAN, from, ms); }
uint32_t scanlog_gen(void) { return mine() ? pagebuf_gen() : 0u; }
uint32_t scanlog_first(void) { return mine() ? pagebuf_first() : 0u; }
uint32_t scanlog_next(void) { return mine() ? pagebuf_next() : 0u; }
int      scanlog_done(void) { return mine() && pagebuf_done(); }
uint32_t scanlog_asked_at(void) { return mine() ? pagebuf_asked_at() : s_ms; }

int scanlog_get(uint32_t seq, scanent_t *e)
{
	pack_t p;
	int k;
	if (!mine() || pagebuf_get(seq, &p, sizeof(p)) != sizeof(p)) return 0;
	e->key = DP_KEY(p.k & 0x8000u ? 'J' : 'B', (p.k & 0x7FFFu) + 20000u);
	for (k = 0; k < 6; k++) { e->val[2*k] = CH[p.v[k] >> 4]; e->val[2*k+1] = CH[p.v[k] & 15u]; }
	return 1;
}
