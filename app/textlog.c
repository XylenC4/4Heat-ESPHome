#include <string.h>
#include "textlog.h"
#include "flash_map.h"
#include "nvm.h"

#define TL_MAGIC 0x54584C31u                /* "1LXT" */
typedef struct { uint32_t magic; uint16_t n, check; } tlhdr_t;
typedef struct { tlhdr_t h; scanent_t e[TL_MAX]; } tlrows_t;    /* 8 + 31 * 16 = 504 bytes: two rows */

static scanent_t s_e[TL_MAX];               /* collected during a discovery */
static uint8_t   s_n, s_active;
static uint32_t  s_count;                   /* entries readable in flash */

static const tlrows_t *rows(void) { return (const tlrows_t *)TEXTLOG_BASE; }

void textlog_init(void)
{
	const tlhdr_t *h = &rows()->h;
	s_count = (h->magic == TL_MAGIC && h->n <= TL_MAX && h->check == (uint16_t)~h->n) ? h->n : 0;
	s_active = 0;
}

int textlog_letter(char q) { return q == 'C' || q == 'E' || q == 'G' || q == 'R' || q == 'T'; }

void textlog_begin(void) { s_n = 0; s_active = 1; }

void textlog_add(uint32_t key, const char *val12)
{
	int i;
	if (!s_active || s_n >= TL_MAX) return;
	for (i = 0; i < s_n; i++)               /* e.g. C ignores the ID: 1000 times the same text */
		if ((s_e[i].key >> 24) == (key >> 24) && !memcmp(s_e[i].val, val12, 12)) return;
	s_e[s_n].key = key;
	memcpy(s_e[s_n].val, val12, 12);
	s_n++;
}

void textlog_end(void)
{
	tlrows_t t;                             /* on the stack: written in one go (nvm_program erases its rows) */
	if (!s_active) return;
	s_active = 0;
	t.h.magic = TL_MAGIC; t.h.n = s_n; t.h.check = (uint16_t)~s_n;
	memcpy(t.e, s_e, (uint32_t)s_n * sizeof(scanent_t));
	nvm_program(TEXTLOG_BASE, (const uint8_t *)&t, sizeof(tlhdr_t) + (uint32_t)s_n * sizeof(scanent_t));
	s_count = s_n;
}

uint32_t textlog_count(void) { return s_active ? 0 : s_count; }

scanent_t textlog_get(uint32_t i)
{
	scanent_t e;
	memcpy(&e, &rows()->e[i], sizeof(e));
	return e;
}
