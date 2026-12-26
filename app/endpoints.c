#include <string.h>
#include "endpoints.h"
#include "stove.h"
#include "stove_link.h"
#include "wifilog.h"

#define EP_MAGIC 0x31485045u       /* "EPH1": change it with the layout */
#define T_NEVER  0xFFFFFFFFu
#define J0       30000u

/* one value of one endpoint; k = letter bit | id - 20000 */
typedef struct __attribute__((packed, aligned(2))) {
	uint16_t k, times, changes;    /* changes: only right in the newest value */
	int32_t  val;
	uint32_t t;                    /* log clock when it last became this value */
} hv_t;

/* In order of time: the newest value of an endpoint is its last entry. */
static struct { uint32_t magic, n; hv_t v[EP_POOL]; uint32_t magic2; } H __attribute__((section(".ephist")));

static uint8_t  s_repeats;         /* this board repeats its J values */
static uint32_t s_j0;              /* list index of J30000 */

static uint16_t pack(uint32_t key) { return (uint16_t)((DP_LETTER(key) == 'J' ? 0x8000u : 0u) | ((DP_ID(key) - 20000u) & 0x7FFFu)); }
static uint32_t unpack(uint16_t k) { return DP_KEY(k & 0x8000u ? 'J' : 'B', (k & 0x7FFFu) + 20000u); }

static int nonzero(uint32_t n)
{
	const scanent_t e = scanlog_get(n);
	int i;
	for (i = 0; i < 12; i++) if (e.val[i] != '0') return 1;
	return 0;
}

/* Does J30000 + n show the same as J30000 + n + 256, for all n? Values change
   while scanning, so only "zero or not" is compared. */
void ep_list_ready(void)
{
	int32_t i = scanlog_find(DP_KEY('J', J0));
	uint32_t k, both = 0, one = 0;
	s_repeats = 0;
	if (i < 0 || (uint32_t)i + 999u >= scanlog_count() || scanlog_key((uint32_t)i + 999u) != DP_KEY('J', J0 + 999u)) return;
	for (k = 0; k + 256u < 1000u; k++) {
		int a = nonzero((uint32_t)i + k), b = nonzero((uint32_t)i + k + 256u);
		both += (uint32_t)(a & b); one += (uint32_t)(a ^ b);
	}
	s_j0 = (uint32_t)i;
	s_repeats = both >= 6u && one * 8u <= both;
}

void ep_list_gone(void) { s_repeats = 0; }

/* which endpoints may be in the log: spares most list rows the search */
static uint32_t s_has[16];
static uint32_t has_bit(uint16_t k) { return (k & 255u) | (k & 0x8000u ? 256u : 0u); }
static void     has_set(uint16_t k) { uint32_t b = has_bit(k); s_has[b >> 5] |= 1u << (b & 31u); }

void ep_init(void)
{
	uint32_t i;
	if (H.magic != EP_MAGIC || H.magic2 != EP_MAGIC || H.n > EP_POOL) {
		H.magic = H.magic2 = EP_MAGIC;
		H.n = 0;
	}
	for (i = 0; i < H.n; i++) has_set(H.v[i].k);
	ep_list_ready();
}

uint32_t ep_canon(uint32_t key)
{
	uint32_t id;
	if (!s_repeats || !scanlog_count() || DP_LETTER(key) != 'J') return key;
	id = DP_ID(key);
	while (id >= 10000u) id -= 10000u;     /* no hardware division; at most 5 rounds */
	return DP_KEY('J', J0 + (id & 255u));
}

static int newest(uint16_t k)
{
	uint32_t b = has_bit(k);
	int i;
	if (!(s_has[b >> 5] >> (b & 31u) & 1u)) return -1;
	for (i = (int)H.n - 1; i >= 0; i--) if (H.v[i].k == k) return i;
	return -1;
}

static void drop(int i)
{
	H.n--;
	memmove(&H.v[i], &H.v[i+1], (H.n - (uint32_t)i) * sizeof(hv_t));
}

/* make room for a value of endpoint k; 0 = full */
static int make_room(uint16_t k)
{
	int i, j, c = 0, first = -1;
	for (i = 0; i < (int)H.n; i++) if (H.v[i].k == k) { if (first < 0) first = i; c++; }
	if (c >= EP_VALUES) { drop(first); return 1; }
	if (H.n < EP_POOL) return 1;
	for (i = 0; i < (int)H.n; i++) {       /* oldest value that is not an endpoint's newest */
		for (j = i + 1; j < (int)H.n && H.v[j].k != H.v[i].k; j++) { }
		if (j < (int)H.n) { drop(i); return 1; }
	}
	return 0;
}

static int add(uint16_t k, int32_t val, uint32_t times, uint32_t changes, uint32_t t)
{
	hv_t *h;
	if (!make_room(k)) return 0;
	h = &H.v[H.n++];
	h->k = k; h->val = val; h->t = t;
	has_set(k);
	h->times = (uint16_t)(times > 65535u ? 65535u : times);
	h->changes = (uint16_t)(changes > 65535u ? 65535u : changes);
	return 1;
}

void ep_seen(uint32_t key, int32_t v)
{
	uint32_t c = ep_canon(key), changes = 0, times = 1;
	uint16_t k = pack(c);
	int i, n;
	if (c != key && DP_ID(key) >= 40000u) return;      /* another format of the value */
	if (c != key && DP_ID(key) < 30000u && v > 32767) v -= 65536;   /* unsigned format of the signed value */
	n = newest(k);
	if (n >= 0) {
		if (H.v[n].val == v) return;
		changes = H.v[n].changes;
	} else {                                           /* first change: compare with the discovery */
		int32_t old, li = scanlog_find(c);
		if (li < 0 || !stove_decode(c, scanlog_get((uint32_t)li).val, &old) || old == v) return;
		if (H.n + 2u > EP_POOL && !make_room(k)) return;
		add(k, old, 1, 0, T_NEVER);
	}
	for (i = 0; i < (int)H.n; i++)
		if (H.v[i].k == k && H.v[i].val == v) { times = H.v[i].times + 1u; drop(i); break; }
	add(k, v, times, changes + 1u, wifilog_now());
}

int ep_changed(uint32_t key) { return newest(pack(ep_canon(key))) >= 0; }

int ep_value(const scanent_t *e, uint32_t *v)
{
	uint32_t c = ep_canon(e->key), b, m;
	int32_t x;
	int n = newest(pack(c));
	if (c == e->key || DP_ID(e->key) < 40000u) {
		if (n >= 0) x = H.v[n].val;
		else if (!(c == e->key ? stove_decode(c, e->val, &x) : stove_decode(c, scanlog_get(s_j0 + DP_ID(c) - J0).val, &x))) return 0;
		if (c != e->key && DP_ID(e->key) < 30000u && x < 0) x += 65536;
		*v = (uint32_t)x;
		return 1;
	}
	if (n >= 0) x = H.v[n].val;
	else if (!stove_parse_val(scanlog_get(s_j0 + DP_ID(c) - J0).val, &x)) return 0;
	if (DP_ID(e->key) >= 50000u && (x > 21474836 || x < -21474836)) return 0;
	if (DP_ID(e->key) >= 50000u) { *v = (uint32_t)x * 100u; return 1; }
	if ((uint32_t)x > 511u) return 0;
	for (*v = 0, m = 1, b = (uint32_t)x; b; b >>= 1, m *= 10u) if (b & 1u) *v += m;   /* binary digits */
	return 1;
}

uint32_t ep_next(uint16_t *i)
{
	while (*i < scanlog_count()) {
		uint32_t key = scanlog_key((*i)++);
		if (ep_canon(key) == key && stove_find(key) < 0) return key;   /* the others are polled anyway */
	}
	return 0;
}

static int num(char *b, int n, uint32_t u)
{
	char t[10]; int k = 0;
	do { t[k++] = (char)('0' + u % 10u); u /= 10u; } while (u);
	while (k) b[n++] = t[--k];
	return n;
}

int ep_changes_fill(char *b, int max, int32_t *pos)
{
	static const char HD[] = "HTTP/1.0 200 OK\r\nContent-Type:text/plain\r\nConnection:close\r\n\r\n#\n";
	int n = 0, i;
	uint32_t now = wifilog_now();
	if (*pos == 0) { memcpy(b, HD, sizeof(HD) - 1); n = sizeof(HD) - 1; }
	for (; *pos < (int32_t)H.n && n < max - 200; (*pos)++) {
		const hv_t *h = &H.v[*pos];
		if (newest(h->k) != *pos) continue;        /* one line per endpoint */
		b[n++] = DP_LETTER(unpack(h->k)); n = num(b, n, DP_ID(unpack(h->k)));
		b[n++] = ';'; n = num(b, n, h->changes);
		for (i = *pos; i >= 0; i--) {
			const hv_t *x = &H.v[i];
			if (x->k != h->k) continue;
			b[n++] = ';'; if (x->val < 0) b[n++] = '-';
			n = num(b, n, x->val < 0 ? 0u - (uint32_t)x->val : (uint32_t)x->val);
			b[n++] = ','; n = num(b, n, x->times); b[n++] = ',';
			if (x->t == T_NEVER) b[n++] = '-'; else n = num(b, n, now >= x->t ? now - x->t : 0u);
		}
		b[n++] = '\n';
	}
	if (*pos >= (int32_t)H.n) *pos = -1;
	return n;
}
