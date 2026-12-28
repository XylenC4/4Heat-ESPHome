#include <string.h>
#include "probe.h"
#include "flash_map.h"
#include "slot.h"
#include "nvm.h"
#include "wdt.h"

#define PE_MAGIC 0xA5u
#define PER_ROW  (256u / sizeof(probeent_t))
#define PROBE_MAX ((APP_MAX / 256u - 1u) * PER_ROW)    /* last row stays erased: the end mark */

extern int ota_own_slot(void);
extern int portal_ota_busy(void);

uint8_t  g_probe_on;
uint32_t g_probe_done, g_probe_total;

static probeent_t s_row[256 / sizeof(probeent_t)];
static uint32_t   s_n;              /* entries, flushed + in s_row */

uint32_t probe_area(void) { return SLOT_ADDR(!ota_own_slot()); }

void probe_init(void)
{
	const probeent_t *e = (const probeent_t *)probe_area();
	slotrec_t r;
	s_n = 0;
	slot_load(&r);
	if (r.valid >> !ota_own_slot() & 1u) return;   /* a firmware there, not probe data */
	while (s_n < PROBE_MAX && e[s_n].magic == PE_MAGIC) s_n++;
}

int probe_begin(void)
{
	slotrec_t r;
	int other = !ota_own_slot();
	if (portal_ota_busy()) return 0;
	slot_load(&r);
	if (r.valid >> other & 1u) {           /* 5 presses must not start probe data */
		r.valid &= (uint8_t)~(1u << other);
		slot_save(&r);
	}
	nvm_erase_row(probe_area());
	s_n = 0;
	g_probe_done = 0;
	g_probe_total = (uint32_t)(sizeof(PROBE_LETTERS) - 1u) * PROBE_BLOCKS * PROBE_PER;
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

void probe_add(char q, uint32_t id, const uint8_t *raw18)
{
	probeent_t *e;
	if (!g_probe_on || s_n >= PROBE_MAX) return;
	if (portal_ota_busy()) { g_probe_on = 0; return; }     /* the upload takes the area */
	e = &s_row[s_n % PER_ROW];
	memset(e, 0xFF, sizeof(*e));
	e->magic = PE_MAGIC; e->q = (uint8_t)q; e->id = id;
	memcpy(e->raw, raw18, 18);
	if (++s_n % PER_ROW == 0) write_row(s_n - PER_ROW, PER_ROW);
}

void probe_end(void)
{
	if (g_probe_on && s_n % PER_ROW) write_row(s_n - s_n % PER_ROW, s_n % PER_ROW);
	g_probe_on = 0;
}

uint32_t probe_count(void) { return s_n; }

probeent_t probe_get(uint32_t i)
{
	probeent_t e;
	if (g_probe_on && i >= s_n - s_n % PER_ROW) e = s_row[i % PER_ROW];   /* not written yet */
	else memcpy(&e, (const void *)(probe_area() + i * sizeof(probeent_t)), sizeof(e));
	return e;
}
