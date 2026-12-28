#include <string.h>
#include "wifilog.h"
#include "dbg.h"
#ifndef WIFILOG_TEST
#include "driver/include/m2m_wifi.h"
#endif

#define WL_MAGIC   0x31474C57u     /* "WLG1": change it with the layout */
#define RSSI_MS    20000u

typedef struct { uint32_t t; uint8_t type, v; int8_t rssi; uint8_t n; uint8_t mac[6]; uint8_t pad[2]; } ev_t;
typedef struct { uint32_t t; int8_t rmin, rmax; uint8_t ok, lost; uint16_t rtt; uint8_t conns, served; } smp_t;

/* Fixed address, not cleared at start: survives restarts and uploads, not a
   power cut. */
static struct {
	uint32_t magic;
	uint32_t s;                    /* log clock: seconds, goes on after a restart */
	uint16_t ev_i, ev_n;           /* next slot, used */
	uint16_t sm_i, sm_n;
	ev_t     ev[WL_EVENTS];
	smp_t    sm[WL_SAMPLES];
	uint32_t magic2;
} L __attribute__((section(".wifilog")));

static uint32_t s_ms, s_rssi_at, s_boot;
static smp_t   *s_cur;             /* sample being filled */

uint32_t wifilog_now(void) { return L.s; }

static void sample_new(void)
{
	s_cur = &L.sm[L.sm_i];
	memset(s_cur, 0, sizeof(*s_cur));
	s_cur->t = L.s;
	L.sm_i = (uint16_t)((L.sm_i + 1) % WL_SAMPLES);
	if (L.sm_n < WL_SAMPLES) L.sm_n++;
}

void wifilog_init(uint8_t rcause, int slot)
{
	if (L.magic != WL_MAGIC || L.magic2 != WL_MAGIC || L.ev_i >= WL_EVENTS || L.ev_n > WL_EVENTS ||
	    L.sm_i >= WL_SAMPLES || L.sm_n > WL_SAMPLES) {
		memset(&L, 0, sizeof(L));
		L.magic = L.magic2 = WL_MAGIC;
	}
	/* The mailbox is not zeroed: a reason set just before a firmware restart
	   is still there after it. Power, button, watchdog or debugger leave none. */
	MB.last_why = ((rcause & 0x40u) && (MB.why >> 16) == (MB_WHY >> 16)) ? MB.why : 0;
	MB.why  = 0;
	MB.slot = MB_SLOT | (uint32_t)slot;
	s_boot = L.s;
	s_ms = 0; s_rssi_at = 0;
	sample_new();
	wifilog_ev(WL_BOOT, 0, (int8_t)(slot + 1), rcause);
}

void wifilog_ev(uint8_t type, const uint8_t *mac, int8_t rssi, uint8_t v)
{
	static const uint8_t none[6];
	ev_t *e;
	int k;
	if (!mac) mac = none;
	if (type == WL_REBOOT) MB.why = MB_WHY | v;   /* for the ESP32's log after the restart */
	/* A long outage repeats the same few failures: count them, so that they
	   don't push out how it began. */
	if (type == WL_NO_AP || type == WL_NO_JOIN || type == WL_NO_IP || type == WL_NO_DNS ||
	    type == WL_OTHER_AP || type == WL_REFUSED || type == WL_PING_LOST) {
		for (k = 1; k <= 8 && k <= L.ev_n; k++) {
			e = &L.ev[(L.ev_i + WL_EVENTS - k) % WL_EVENTS];
			if (e->type == WL_UP || e->type == WL_DOWN || e->type == WL_BOOT || e->type == WL_PING_BACK) break;
			if (e->type != type || memcmp(e->mac, mac, 6)) continue;
			if (type != WL_PING_LOST && e->v != v) continue;
			e->v = v;
			if (e->n < 255) e->n++;
			return;
		}
	}
	e = &L.ev[L.ev_i];
	memset(e, 0, sizeof(*e));
	e->t = L.s; e->type = type; e->v = v; e->rssi = rssi; e->n = 1;
	memcpy(e->mac, mac, 6);
	L.ev_i = (uint16_t)((L.ev_i + 1) % WL_EVENTS);
	if (L.ev_n < WL_EVENTS) L.ev_n++;
}

static void inc(uint8_t *c) { if (*c < 255) (*c)++; }

void wifilog_rssi(int8_t r)
{
	if (!s_cur || r >= 0) return;          /* 0 = not connected */
	if (!s_cur->rmin || r < s_cur->rmin) s_cur->rmin = r;
	if (!s_cur->rmax || r > s_cur->rmax) s_cur->rmax = r;
}

void wifilog_ping(int ok, uint32_t rtt)
{
	if (!s_cur) return;
	inc(ok ? &s_cur->ok : &s_cur->lost);
	if (ok && rtt > s_cur->rtt) s_cur->rtt = rtt > 65535u ? 65535u : (uint16_t)rtt;
}

void wifilog_web(int answered) { if (s_cur) inc(answered ? &s_cur->served : &s_cur->conns); }

void wifilog_tick(uint32_t ms, int connected)
{
	while (ms - s_ms >= 1000u) { s_ms += 1000u; L.s++; }
	if (s_cur && L.s - s_cur->t >= WL_SLOT_S) sample_new();
	if (connected && ms - s_rssi_at >= RSSI_MS) {
		s_rssi_at = ms;
		m2m_wifi_req_curr_rssi();      /* -> wifilog_rssi() */
	}
}

/* ---------------- text ---------------- */
static int sa(char *b, int n, int max, const char *s) { while (*s && n < max-1) b[n++] = *s++; return n; }
static int ia(char *b, int n, int max, int32_t v)
{
	char t[12]; int k = 0; uint32_t u = v < 0 ? 0u - (uint32_t)v : (uint32_t)v;
	if (v < 0) n = sa(b, n, max, "-");
	do { t[k++] = (char)('0' + u % 10u); u /= 10u; } while (u);
	while (k && n < max-1) b[n++] = t[--k];
	return n;
}
static int ma(char *b, int n, int max, const uint8_t *m)
{
	static const char h[] = "0123456789abcdef";
	int i; char t[4] = { ' ', 0, 0, 0 };
	for (i = 0; i < 6; i++) { t[0] = i ? ':' : ' '; t[1] = h[m[i] >> 4]; t[2] = h[m[i] & 15]; n = sa(b, n, max, t); }
	return n;
}

static const char *chip_err(uint8_t v)
{
	static const char *const t[] = { "", " (not found)", " (join failed)", " (wrong password?)", " (association failed)", " (still connecting)" };
	return v < 6 ? t[v] : " (unknown error)";
}

static int ev_text(char *b, int n, int max, const ev_t *e)
{
	static const char *const why[] = { "?", "router does not answer", "Wi-Fi chip refuses commands", "no IP for 5 min", "no connection for 5 min", "upload or settings",
	                                    "servers do not open", "nothing from Home Assistant",
	                                    "firmware update to BOOT0", "firmware update to BOOT1", "settings" };
	switch (e->type) {
	case WL_BOOT:
		n = sa(b, n, max, "Started: ");
		n = sa(b, n, max, e->v & 0x40 ? "restart by firmware" : e->v & 0x20 ? "watchdog" : e->v & 0x10 ? "reset button" :
		                  e->v & 0x06 ? "supply voltage dropped" : e->v & 0x01 ? "power on" : "unknown");
		if (e->rssi == 1 || e->rssi == 2) n = sa(b, n, max, e->rssi == 1 ? ", BOOT0" : ", BOOT1");
		break;
	case WL_UP:
		n = sa(b, n, max, "Connected to"); n = ma(b, n, max, e->mac);
		if (e->rssi) { n = sa(b, n, max, ", "); n = ia(b, n, max, e->rssi); n = sa(b, n, max, " dBm"); }
		n = sa(b, n, max, e->v ? ", DNS ok" : ", no DNS answer");
		break;
	case WL_DOWN:     n = sa(b, n, max, "Connection lost (code "); n = ia(b, n, max, e->v); n = sa(b, n, max, ")"); break;
	case WL_NO_AP:    n = sa(b, n, max, "No access point of the network found"); break;
	case WL_NO_JOIN:  n = sa(b, n, max, "Could not join"); n = ma(b, n, max, e->mac); n = sa(b, n, max, chip_err(e->v)); break;
	case WL_NO_IP:    n = sa(b, n, max, "No IP address in time from"); n = ma(b, n, max, e->mac); break;
	case WL_NO_DNS:   n = sa(b, n, max, "DNS does not answer at"); n = ma(b, n, max, e->mac); break;
	case WL_OTHER_AP: n = sa(b, n, max, "Chip joined another access point:"); n = ma(b, n, max, e->mac); break;
	case WL_PING_LOST: n = sa(b, n, max, "Router did not answer"); break;
	case WL_PING_BACK: n = sa(b, n, max, "Router answers again"); break;
	case WL_REFUSED:  n = sa(b, n, max, "Wi-Fi chip refused a command"); break;
	case WL_REBOOT:   n = sa(b, n, max, "Restarting: "); n = sa(b, n, max, why[e->v < sizeof(why) / sizeof(why[0]) ? e->v : 0]); break;
	default:          n = sa(b, n, max, "?"); break;
	}
	if (e->n > 1) { n = sa(b, n, max, " x"); n = ia(b, n, max, e->n); }
	return n;
}

/* "#<seconds since start>", then newest first:
   "E;<seconds ago>;<text>" and
   "S;<seconds ago>;<dBm min>;<max>;<pings ok>;<lost>;<slowest ms>;<web requests>;<answered>" */
int wifilog_fill(char *b, int max, int32_t *pos)
{
	int n = 0, k;
	if (*pos == 0) {
		n = sa(b, n, max, "HTTP/1.0 200 OK\r\nContent-Type:text/plain;charset=utf-8\r\nConnection:close\r\n\r\n#");
		n = ia(b, n, max, (int32_t)(L.s - s_boot)); n = sa(b, n, max, "\n");
	}
	for (; *pos < L.ev_n + L.sm_n && n < max - 128; (*pos)++) {
		k = (int)*pos;
		if (k < L.ev_n) {
			const ev_t *e = &L.ev[(L.ev_i + 2*WL_EVENTS - 1 - k) % WL_EVENTS];
			n = sa(b, n, max, "E;"); n = ia(b, n, max, (int32_t)(L.s - e->t)); n = sa(b, n, max, ";");
			n = ev_text(b, n, max, e);
		} else {
			const smp_t *s = &L.sm[(L.sm_i + 2*WL_SAMPLES - 1 - (k - L.ev_n)) % WL_SAMPLES];
			int32_t v[8]; int i;
			v[0] = (int32_t)(L.s - s->t); v[1] = s->rmin; v[2] = s->rmax; v[3] = s->ok; v[4] = s->lost;
			v[5] = s->rtt; v[6] = s->conns; v[7] = s->served;
			n = sa(b, n, max, "S");
			for (i = 0; i < 8; i++) { n = sa(b, n, max, ";"); n = ia(b, n, max, v[i]); }
		}
		n = sa(b, n, max, "\n");
	}
	if (*pos >= L.ev_n + L.sm_n) *pos = -1;
	return n;
}
