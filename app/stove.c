#include <string.h>
#include "stove.h"
#include "stove_link.h"
#include "nvm.h"
#include "flash_map.h"
#include "dbg.h"
#include "dpinfo.h"

#define DPS_MAGIC  0x32504434u                /* "4DP2" (v2: with board identity) */

typedef struct {
	uint32_t magic;
	uint16_t count;
	uint16_t user;                        /* bit 0 = chosen by the user, 1..9 = s_off */
	uint32_t ident;                       /* board identity, 0 = unknown */
	uint32_t crc;                         /* crc32(keys[0..count)) ^ ident */
} dps_hdr_t;

dp_t     g_dp[DP_MAX];
uint16_t g_dp_count;
volatile uint8_t g_dp_set_changed;
static uint32_t s_ident;
static uint8_t  s_user;
static uint16_t s_off;                    /* DPF_BITS datapoint: bits (8 = the byte) not chosen */

static uint32_t s_img[sizeof(dps_hdr_t) / 4 + DP_MAX];   /* flash image */

void stove_init(void)
{
	const dps_hdr_t *h = (const dps_hdr_t *)DPS_BASE;
	uint16_t i;
	g_dp_count = 0; s_ident = 0;
	if (h->magic != DPS_MAGIC || h->count > DP_MAX) return;   /* blank/foreign/old */
	{
		const uint32_t *k = (const uint32_t *)(DPS_BASE + sizeof(dps_hdr_t));
		if ((crc32((const uint8_t *)k, h->count * 4u) ^ h->ident) != h->crc) return;
		for (i = 0; i < h->count; i++) {
			g_dp[i].key = k[i]; g_dp[i].val = 0; g_dp[i].valid = 0; g_dp[i].dirty = 0;
		}
	}
	g_dp_count = h->count;
	s_ident = h->ident;
	s_user = h->user & 1u;
	s_off = h->user >> 1 & 0x1FFu;
}

uint32_t stove_ident(void) { return s_ident; }

static void persist(void)
{
	dps_hdr_t *h = (dps_hdr_t *)s_img;
	uint32_t  *k = s_img + sizeof(dps_hdr_t) / 4;
	uint16_t i;
	for (i = 0; i < g_dp_count; i++) k[i] = g_dp[i].key;
	h->magic = DPS_MAGIC; h->count = g_dp_count; h->user = (uint16_t)(s_user | s_off << 1); h->ident = s_ident;
	h->crc = crc32((const uint8_t *)k, g_dp_count * 4u) ^ s_ident;
	nvm_program(DPS_BASE, (const uint8_t *)s_img, sizeof(dps_hdr_t) + g_dp_count * 4u);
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
	s_user = 0; s_off = 0;
	if (n == g_dp_count && ident == s_ident) {
		for (i = 0; i < n; i++) if (keys[i] != g_dp[i].key) break;
		if (i == n) return;                    /* same board, same set */
	}
	for (i = 0; i < n; i++) {
		g_dp[i].key = keys[i]; g_dp[i].val = 0; g_dp[i].valid = 0; g_dp[i].dirty = 1;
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

int stove_bit_on(int b) { return !(s_off >> b & 1u); }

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
	if (aut) { t++; n--; }
	for (pass = 0; pass < 2; pass++) {             /* 0 = check everything, 1 = apply */
		uint32_t bkey = 0, m = 0;                  /* the DPF_BITS datapoint and what is chosen of it */
		for (i = 0; i < n; ) {
			uint32_t key; int at, on, bit = -1;
			const dpinfo_t *d;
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
			d = dpinfo_find(key);
			if (d && (d->flags & DPF_BITS)) {
				if (!bkey) { bkey = key; m = at < 0 ? 0 : ~(uint32_t)s_off & 0x1FFu; }
				if (bit < 0) bit = STOVE_BYTE;
				if (aut && on && bit == STOVE_BYTE) m = 0x1FFu;   /* automatic: the byte and all its bits */
				else if (on) m |= 1u << bit; else m &= ~(1u << bit);
				continue;
			}
			if (bit >= 0) return -1;
			if (on == (at >= 0)) continue;
			if (!pass) cnt += on ? 1 : -1;
			else if (on) dp_insert(key);
			else dp_remove(at);
		}
		if (bkey) {
			int at = stove_find(bkey);
			if (!pass) cnt += (m != 0) - (at >= 0);
			else {
				if (m && at < 0) dp_insert(bkey);
				if (!m && at >= 0) dp_remove(at);
				s_off = m ? (uint16_t)(~m & 0x1FFu) : 0;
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
	if (s_off) g_dp_set_changed = 1;
	s_user = 0; s_off = 0;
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
