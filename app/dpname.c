#include <string.h>
#include "dpname.h"
#include "stove.h"
#include "nvm.h"
#include "flash_map.h"
#include "samd21_regs.h"

/* one flash page per datapoint. Up to 1.16 only the name, its CRC over the 32
   name bytes; since then also unit and limits, the CRC over all after it.
   1.19.0: the update interval in flags bits 16..31 (0 in older entries), and
   F_BITX: bitwise the other way than the table says. */
typedef struct { uint32_t key, crc; char name[DPNAME_LEN + 1]; char unit[DPUNIT_LEN + 1]; int32_t lo, hi; uint32_t flags; } slot_t;
#define F_LIM  1u
#define F_BITX 2u
#define F_IV   16             /* shift of the interval in flags */
#define META   0x4154454Du   /* "META" in the CRC: tells the formats apart */
typedef char slot_is_64[sizeof(slot_t) == 64 ? 1 : -1];
#define SLOTS   ((const slot_t *)DPNAME_BASE)
#define PER_ROW ((int)(FLASH_ROW_SZ / sizeof(slot_t)))
static int s_used;                 /* slots up to the last used one */

static uint32_t crc_new(const slot_t *s) { return crc32((const uint8_t *)s->name, sizeof(*s) - 8u) ^ s->key ^ META; }
static int is_new(const slot_t *s) { return s->crc == crc_new(s) && s->unit[DPUNIT_LEN] == 0; }
static int slot_ok(const slot_t *s)
{
	return s->key != 0xFFFFFFFFu && s->name[DPNAME_LEN] == 0 &&
	       (is_new(s) || (crc32((const uint8_t *)s->name, DPNAME_LEN) ^ s->key) == s->crc);
}

/* Name by name into the new row, the old row goes last: a power cut in
   between loses nothing. Only rows that hold valid names are erased: they
   cannot be part of a firmware. */
static void move_from(uint32_t from)
{
	slot_t row[4];
	const slot_t *o = (const slot_t *)from;
	int i, k, n;
	for (i = 0; i < DPNAME_MAX; i += PER_ROW, o += PER_ROW) {
		memcpy(row, &SLOTS[i], sizeof(row));
		for (k = n = 0; k < PER_ROW; k++) if (slot_ok(&o[k])) { row[k] = o[k]; n = 1; }
		if (!n) continue;
		nvm_program((uint32_t)(uintptr_t)&SLOTS[i], (const uint8_t *)row, sizeof(row));
		nvm_erase_row((uint32_t)(uintptr_t)o);
	}
}

extern const volatile uint32_t g_boot_mark;   /* flash.ld.in */

/* Names are moved only from places that cannot hold a firmware under the
   bootloader there (flash_map.h). The new place may still hold the list of
   1.16/1.17's discovery: without a valid entry it is erased once. */
void dpname_move(void)
{
	uint32_t a;
	int i, any = 0;
	if (g_boot_mark == BOOT_MARK4) return;   /* all moved before this bootloader came */
	for (i = 0; i < DPNAME_MAX; i++) any |= slot_ok(&SLOTS[i]);
	if (!any) for (a = DPNAME_BASE; a < DPNAME_BASE + DPNAME_MAX * 64u; a += FLASH_ROW_SZ) {
		const uint32_t *w = (const uint32_t *)a; int k;
		for (k = 0; k < 64 && w[k] == 0xFFFFFFFFu; k++) { }
		if (k < 64) nvm_erase_row(a);
	}
	move_from(DPNAME_MAP3);               /* 1.16, 1.17 */
	if (g_boot_mark == BOOT_MARK3) return;   /* the older places are in BOOT0/BOOT1 there */
	move_from(DPNAME_OLD);                /* up to 1.10.4 */
	move_from(DPNAME_PREV);               /* up to 1.15 */
}

void dpname_init(void)
{
	int i;
	s_used = 0;
	for (i = 0; i < DPNAME_MAX; i++) if (slot_ok(&SLOTS[i])) s_used = i + 1;
}

static int find(uint32_t key)
{
	int i;
	for (i = 0; i < s_used; i++) if (SLOTS[i].key == key && slot_ok(&SLOTS[i])) return i;
	return -1;
}

const char *dpname_get(uint32_t key) { int i = find(key); return i < 0 || !SLOTS[i].name[0] ? 0 : SLOTS[i].name; }
const char *dpname_unit(uint32_t key) { int i = find(key); return i < 0 || !is_new(&SLOTS[i]) || !SLOTS[i].unit[0] ? 0 : SLOTS[i].unit; }
int dpname_lim(uint32_t key, int32_t *lo, int32_t *hi)
{
	int i = find(key);
	if (i < 0 || !is_new(&SLOTS[i]) || !(SLOTS[i].flags & F_LIM)) return 0;
	*lo = SLOTS[i].lo; *hi = SLOTS[i].hi;
	return 1;
}

uint32_t dpname_iv(uint32_t key)
{
	int i = find(key);
	return i < 0 || !is_new(&SLOTS[i]) ? 0 : SLOTS[i].flags >> F_IV;
}

int dpname_bitx(uint32_t key)
{
	int i = find(key);
	return i >= 0 && is_new(&SLOTS[i]) && (SLOTS[i].flags & F_BITX) != 0;
}

/* Printable, valid UTF-8 (Home Assistant drops the connection otherwise), no
   ';' (separator of our lists). */
static int name_ok(const char *s, int n)
{
	int i = 0, k;
	if (n > DPNAME_LEN) return 0;
	while (i < n) {
		uint8_t c = (uint8_t)s[i++];
		if (c < 0x20 || c == 0x7F || c == ';') return 0;
		if (c < 0x80) continue;
		k = c >= 0xC2 && c <= 0xDF ? 1 : c >= 0xE0 && c <= 0xEF ? 2 : c >= 0xF0 && c <= 0xF4 ? 3 : 0;
		if (!k || i + k > n) return 0;
		if ((c == 0xE0 && (uint8_t)s[i] < 0xA0) || (c == 0xED && (uint8_t)s[i] > 0x9F) ||
		    (c == 0xF0 && (uint8_t)s[i] < 0x90) || (c == 0xF4 && (uint8_t)s[i] > 0x8F)) return 0;
		while (k--) if (((uint8_t)s[i++] & 0xC0) != 0x80) return 0;
	}
	return 1;
}

static void trim(const char **s, int *n) { while (*n && **s == ' ') { (*s)++; (*n)--; } while (*n && (*s)[*n-1] == ' ') (*n)--; }

/* all empty, lim 0 and iv 0 removes the entry. A full table takes the place
   of a datapoint that is no longer in the ESPHome set. */
int dpname_set_meta(uint32_t key, const char *s, int n, const char *u, int un, int lim, int32_t lo, int32_t hi, uint32_t iv, int bitx)
{
	slot_t row[4], *e;
	int i = find(key), r, keep, same;
	const char *on, *ou; int32_t ol = 0, oh = 0; int olim;
	trim(&s, &n); trim(&u, &un);
	if (!name_ok(s, n) || un > DPUNIT_LEN || !name_ok(u, un) || (lim && lo > hi) || iv > DPIV_MAX) return -1;
	on = dpname_get(key); ou = dpname_unit(key); olim = dpname_lim(key, &ol, &oh);
	same = (on ? (int)strlen(on) == n && !memcmp(on, s, (uint32_t)n) : !n) &&
	       (ou ? (int)strlen(ou) == un && !memcmp(ou, u, (uint32_t)un) : !un) &&
	       olim == (lim != 0) && (!lim || (ol == lo && oh == hi)) && dpname_bitx(key) == (bitx != 0);
	keep = n || un || lim || iv || bitx;
	if (i < 0) {
		if (!keep) return 1;                   /* nothing to save, nothing changed */
		for (i = 0; i < DPNAME_MAX && slot_ok(&SLOTS[i]); i++) { }
		if (i == DPNAME_MAX) for (i = 0; i < DPNAME_MAX && stove_find(DP_BASEKEY(SLOTS[i].key)) >= 0; i++) { }
		if (i == DPNAME_MAX) return -2;
	}
	r = i / PER_ROW * PER_ROW;
	memcpy(row, &SLOTS[r], sizeof(row));
	e = &row[i-r];
	memset(e, keep ? 0 : 0xFF, sizeof(slot_t));
	if (keep) {
		memcpy(e->name, s, (uint32_t)n);
		memcpy(e->unit, u, (uint32_t)un);
		e->key = key; e->flags = (lim ? F_LIM : 0) | (bitx ? F_BITX : 0) | iv << F_IV; e->lo = lim ? lo : 0; e->hi = lim ? hi : 0;
		e->crc = crc_new(e);
	}
	nvm_program((uint32_t)(uintptr_t)&SLOTS[r], (const uint8_t *)row, sizeof(row));
	dpname_init();
	return same;
}
