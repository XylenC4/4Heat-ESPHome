#include <string.h>
#include "stove.h"
#include "stove_link.h"
#include "nvm.h"
#include "flash_map.h"
#include "dbg.h"
#include "dpinfo.h"
#include "dpname.h"

#define DPS_MAGIC2 0x32504434u                /* "4DP2": with board identity, user bits 1..9 = s_off of the one DPF_BITS datapoint */
#define DPS_MAGIC  0x33504434u                /* "4DP3": then after the keys a count and (index << 9 | off) per bitwise datapoint with bits left out */

typedef struct {
	uint32_t magic;
	uint16_t count;
	uint16_t user;                        /* bit 0 = chosen by the user (v2: 1..9 = bits left out) */
	uint32_t ident;                       /* board identity, 0 = unknown */
	uint32_t crc;                         /* crc32(keys[0..count), v3 also the bits list) ^ ident */
} dps_hdr_t;

dp_t     g_dp[DP_MAX];
uint16_t g_dp_count;
volatile uint8_t g_dp_set_changed;
static uint32_t s_ident;
static uint8_t  s_user;

static uint32_t s_img[sizeof(dps_hdr_t) / 4 + DP_MAX + 1 + STOVE_BW_MAX / 2];   /* flash image */

void stove_init(void)
{
	const dps_hdr_t *h = (const dps_hdr_t *)DPS_BASE;
	const uint32_t *k = (const uint32_t *)(DPS_BASE + sizeof(dps_hdr_t));
	const uint16_t *bl = (const uint16_t *)(k + h->count);   /* v3: count, then the list */
	uint32_t len;
	uint16_t i;
	g_dp_count = 0; s_ident = 0;
	if ((h->magic != DPS_MAGIC && h->magic != DPS_MAGIC2) || h->count > DP_MAX) return;   /* blank/foreign/old */
	len = h->count * 4u;
	if (h->magic == DPS_MAGIC) { if (bl[0] > STOVE_BW_MAX) return; len += 2u + bl[0] * 2u; }
	if ((crc32((const uint8_t *)k, len) ^ h->ident) != h->crc) return;
	for (i = 0; i < h->count; i++) {
		g_dp[i].key = k[i]; g_dp[i].val = 0; g_dp[i].valid = 0; g_dp[i].dirty = 0; g_dp[i].off = 0;
	}
	g_dp_count = h->count;
	s_ident = h->ident;
	s_user = h->user & 1u;
	if (h->magic == DPS_MAGIC2) {                  /* up to 1.19: one DPF_BITS datapoint */
		for (i = 0; i < g_dp_count; i++) {
			const dpinfo_t *d = dpinfo_find(g_dp[i].key);
			if (d && (d->flags & DPF_BITS)) { g_dp[i].off = h->user >> 1 & 0x1FFu; break; }
		}
	} else for (i = 0; i < bl[0]; i++) if ((bl[1 + i] >> 9) < g_dp_count) g_dp[bl[1 + i] >> 9].off = bl[1 + i] & 0x1FFu;
}

uint32_t stove_ident(void) { return s_ident; }

static void persist(void)
{
	dps_hdr_t *h = (dps_hdr_t *)s_img;
	uint32_t  *k = s_img + sizeof(dps_hdr_t) / 4;
	uint16_t i, *bl = (uint16_t *)(k + g_dp_count), len;
	bl[0] = 0;
	for (i = 0; i < g_dp_count; i++) {
		k[i] = g_dp[i].key;
		if (g_dp[i].off && bl[0] < STOVE_BW_MAX) { bl[0]++; bl[bl[0]] = (uint16_t)(i << 9 | g_dp[i].off); }
	}
	len = (uint16_t)(g_dp_count * 4u + 2u + bl[0] * 2u);
	h->magic = DPS_MAGIC; h->count = g_dp_count; h->user = s_user; h->ident = s_ident;
	h->crc = crc32((const uint8_t *)k, len) ^ s_ident;
	nvm_program(DPS_BASE, (const uint8_t *)s_img, (sizeof(dps_hdr_t) + len + 3u) & ~3u);
}

int stove_find(uint32_t key)
{
	int lo = 0, hi = (int)g_dp_count - 1;
	while (lo <= hi) {
		int mid = (lo + hi) / 2;
		if (g_dp[mid].key == key) return mid;
		if (g_dp[mid].key < key) lo = mid + 1; else hi = mid - 1;
	}
	return -1;
}

void stove_adopt(const uint32_t *keys, uint16_t n, uint32_t ident)
{
	uint16_t i;
	if (n > DP_MAX) n = DP_MAX;
	if (s_user && ident == s_ident && g_dp_count) return;   /* the user's choice stays */
	s_user = 0;
	if (n == g_dp_count && ident == s_ident) {
		for (i = 0; i < n; i++) if (keys[i] != g_dp[i].key) break;
		if (i == n) return;                    /* same board, same set */
	}
	for (i = 0; i < n; i++) {
		g_dp[i].key = keys[i]; g_dp[i].val = 0; g_dp[i].valid = 0; g_dp[i].dirty = 1; g_dp[i].off = 0;
	}
	g_dp_count = n;
	s_ident = ident;
	persist();
	g_dp_set_changed = 1;
	mb_log("stove: datapoint set stored");
}

int stove_user_set(void) { return s_user; }

int stove_parse_key(const char *s, uint32_t *key)
{
	uint32_t id = 0; int k;
	if (s[0] != 'B' && s[0] != 'J') return 0;
	for (k = 1; k < 6; k++) { if (s[k] < '0' || s[k] > '9') return 0; id = id * 10u + (uint32_t)(s[k] - '0'); }
	*key = DP_KEY(s[0], id);
	return 1;
}

int stove_bitwise(uint32_t key)
{
	const dpinfo_t *d = dpinfo_find(key);
	return (d && (d->flags & DPF_BITS)) != (dpname_bitx(key) != 0);
}

int stove_bit_on(int j, int b) { return j < 0 || j >= (int)g_dp_count || !(g_dp[j].off >> b & 1u); }

void stove_bits_all(uint32_t key)
{
	int j = stove_find(key);
	if (j < 0 || !g_dp[j].off) return;
	g_dp[j].off = 0;
	persist();
	g_dp_set_changed = 1;
}

static void dp_insert(uint32_t key)
{
	int at;
	if (g_dp_count >= DP_MAX) return;
	for (at = g_dp_count; at > 0 && g_dp[at-1].key > key; at--) g_dp[at] = g_dp[at-1];
	memset(&g_dp[at], 0, sizeof(dp_t));
	g_dp[at].key = key; g_dp[at].dirty = 1;
	g_dp_count++;
}

static void dp_remove(int at)
{
	g_dp_count--;
	memmove(&g_dp[at], &g_dp[at+1], (g_dp_count - (uint32_t)at) * sizeof(dp_t));
}

int stove_select(const char *t, int n)
{
	int pass, i, cnt = g_dp_count, aut = n > 0 && t[0] == '*';   /* '*': the page's automatic choice */
	struct { uint32_t key; uint16_t m; } bw[STOVE_BW_MAX];       /* bitwise datapoints named: what is chosen of them */
	int nbw;
	if (aut) { t++; n--; }
	for (pass = 0; pass < 2; pass++) {             /* 0 = check everything, 1 = apply */
		nbw = 0;
		for (i = 0; i < n; ) {
			uint32_t key; int at, on, bit = -1, q;
			char c = t[i];
			if (c == ' ' || c == '\n' || c == '\r') { i++; continue; }
			on = c == '+' || (c >= '0' && c <= '7');
			if (c >= '0' && c <= '7') bit = c - '0';
			else if (c >= 'a' && c <= 'h') bit = c - 'a';
			else if (c != '+' && c != '-') return -1;
			if (i + 7 > n || !stove_parse_key(t + i + 1, &key)) return -1;
			i += 7;
			at = stove_find(key);
			if (!pass && on && at < 0 && !stove_link_in_ranges(key)) return -1;
			if (stove_bitwise(key)) {
				for (q = 0; q < nbw && bw[q].key != key; q++) { }
				if (q == nbw) {
					if (nbw == STOVE_BW_MAX) return -1;
					bw[q].key = key; bw[q].m = at < 0 ? 0 : (uint16_t)(~g_dp[at].off & 0x1FFu); nbw++;
				}
				if (bit < 0) bit = STOVE_BYTE;
				if (aut && on && bit == STOVE_BYTE) bw[q].m = 0x1FFu;   /* automatic: the byte and all its bits */
				else if (on) bw[q].m |= (uint16_t)(1u << bit); else bw[q].m &= (uint16_t)~(1u << bit);
				continue;
			}
			if (bit >= 0) return -1;
			if (on == (at >= 0)) continue;
			if (!pass) cnt += on ? 1 : -1;
			else if (on) dp_insert(key);
			else dp_remove(at);
		}
		if (!pass) {                               /* bitwise ones with bits left out: at most STOVE_BW_MAX */
			int part = 0, j, q;
			for (j = 0; j < (int)g_dp_count; j++) {
				for (q = 0; q < nbw && bw[q].key != g_dp[j].key; q++) { }
				if (q == nbw && g_dp[j].off) part++;
			}
			for (q = 0; q < nbw; q++) {
				int at = stove_find(bw[q].key);
				cnt += (bw[q].m != 0) - (at >= 0);
				if (bw[q].m && bw[q].m != 0x1FFu) part++;
			}
			if (part > STOVE_BW_MAX) return -4;
		} else {
			int q;
			for (q = 0; q < nbw; q++) {
				int at = stove_find(bw[q].key);
				if (bw[q].m && at < 0) dp_insert(bw[q].key);
				if (!bw[q].m && at >= 0) dp_remove(at);
				if ((at = stove_find(bw[q].key)) >= 0) g_dp[at].off = (uint16_t)(~bw[q].m & 0x1FFu);
			}
		}
		if (!pass && cnt > DP_MAX) return -2;
		if (!pass && cnt < 1) return -3;
	}
	s_user = !aut;
	if (stove_link_board()) s_ident = stove_link_board();   /* the board it was chosen on */
	persist();
	g_dp_set_changed = 1;
	mb_log(aut ? "stove: datapoints chosen automatically" : "stove: datapoints chosen by the user");
	return 0;
}

void stove_select_auto(void)
{
	uint16_t i;
	for (i = 0; i < g_dp_count; i++) if (g_dp[i].off) { g_dp[i].off = 0; g_dp_set_changed = 1; }
	s_user = 0;
	persist();
}

void stove_set_value(int idx, uint8_t valid, int32_t val)
{
	dp_t *d;
	if (idx < 0 || idx >= (int)g_dp_count) return;
	d = &g_dp[idx];
	if (d->valid != valid || (valid && d->val != val)) d->dirty = 1;
	d->valid = valid;
	d->val = valid ? val : 0;
}

void stove_forget(void)
{
	g_dp_count = 0;
	s_ident = 0;
	persist();
	g_dp_set_changed = 1;
	mb_log("stove: datapoints forgotten");
}
