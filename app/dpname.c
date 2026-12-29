#include <string.h>
#include "dpname.h"
#include "nvm.h"
#include "flash_map.h"
#include "samd21_regs.h"

typedef struct { uint32_t key, crc; char name[56]; } slot_t;    /* one flash page */
#define SLOTS   ((const slot_t *)DPNAME_BASE)
#define PER_ROW ((int)(FLASH_ROW_SZ / sizeof(slot_t)))
static int s_used;                 /* slots up to the last used one */

static int slot_ok(const slot_t *s)
{
	return s->key != 0xFFFFFFFFu && s->name[DPNAME_LEN] == 0 &&
	       (crc32((const uint8_t *)s->name, DPNAME_LEN) ^ s->key) == s->crc;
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

void dpname_move(void)
{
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

const char *dpname_get(uint32_t key) { int i = find(key); return i < 0 ? 0 : SLOTS[i].name; }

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

int dpname_set(uint32_t key, const char *s, int n)
{
	slot_t row[4];
	int i = find(key), r;
	while (n && *s == ' ') { s++; n--; }
	while (n && s[n-1] == ' ') n--;
	if (!name_ok(s, n)) return -1;
	if (i < 0) {
		if (!n) return 0;
		for (i = 0; i < DPNAME_MAX && slot_ok(&SLOTS[i]); i++) { }
		if (i == DPNAME_MAX) return -2;
	}
	r = i / PER_ROW * PER_ROW;
	memcpy(row, &SLOTS[r], sizeof(row));
	memset(&row[i-r], n ? 0 : 0xFF, sizeof(slot_t));
	if (n) {
		memcpy(row[i-r].name, s, (uint32_t)n);
		row[i-r].key = key;
		row[i-r].crc = crc32((const uint8_t *)row[i-r].name, DPNAME_LEN) ^ key;
	}
	nvm_program((uint32_t)(uintptr_t)&SLOTS[r], (const uint8_t *)row, sizeof(row));
	dpname_init();
	return 0;
}
