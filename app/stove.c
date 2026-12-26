#include <string.h>
#include "stove.h"
#include "nvm.h"
#include "flash_map.h"
#include "dbg.h"
#include "scanlog.h"

#define DPS_MAGIC  0x32504434u                /* "4DP2" (v2: with board identity) */

typedef struct {
	uint32_t magic;
	uint16_t count;
	uint16_t user;                        /* 1 = chosen by the user */
	uint32_t ident;                       /* board identity, 0 = unknown */
	uint32_t crc;                         /* crc32(keys[0..count)) ^ ident */
} dps_hdr_t;

dp_t     g_dp[DP_MAX];
uint16_t g_dp_count;
volatile uint8_t g_dp_set_changed;
static uint32_t s_ident;
static uint8_t  s_user;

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
	s_user = h->user == 1;
}

uint32_t stove_ident(void) { return s_ident; }

static void persist(void)
{
	dps_hdr_t *h = (dps_hdr_t *)s_img;
	uint32_t  *k = s_img + sizeof(dps_hdr_t) / 4;
	uint16_t i;
	for (i = 0; i < g_dp_count; i++) k[i] = g_dp[i].key;
	h->magic = DPS_MAGIC; h->count = g_dp_count; h->user = s_user; h->ident = s_ident;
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
	s_user = 0;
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

int stove_select(const char *t, int n)
{
	int pass, i, cnt = g_dp_count;
	for (pass = 0; pass < 2; pass++) {             /* 0 = check everything, 1 = apply */
		for (i = 0; i < n; ) {
			uint32_t key; int at;
			if (t[i] == ' ' || t[i] == '\n' || t[i] == '\r') { i++; continue; }
			if (i + 7 > n || (t[i] != '+' && t[i] != '-') || !stove_parse_key(t + i + 1, &key)) return -1;
			at = stove_find(key);
			if (!pass) {
				if (t[i] == '+' && at < 0) { if (scanlog_find(key) < 0) return -1; cnt++; }
				if (t[i] == '-' && at >= 0) cnt--;
			} else if (t[i] == '-' && at >= 0) {
				g_dp_count--;
				memmove(&g_dp[at], &g_dp[at+1], (g_dp_count - (uint32_t)at) * sizeof(dp_t));
			} else if (t[i] == '+' && at < 0 && g_dp_count < DP_MAX) {
				for (at = g_dp_count; at > 0 && g_dp[at-1].key > key; at--) g_dp[at] = g_dp[at-1];
				memset(&g_dp[at], 0, sizeof(dp_t));
				g_dp[at].key = key; g_dp[at].dirty = 1;
				g_dp_count++;
			}
			i += 7;
		}
		if (!pass && cnt > DP_MAX) return -2;
		if (!pass && cnt < 1) return -3;
	}
	s_user = 1;
	persist();
	g_dp_set_changed = 1;
	mb_log("stove: datapoints chosen by the user");
	return 0;
}

void stove_select_auto(void) { s_user = 0; persist(); }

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
