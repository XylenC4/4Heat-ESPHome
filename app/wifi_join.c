#include <string.h>
#include "socket/include/socket.h"
#include "driver/include/m2m_wifi.h"
#include "wifi_join.h"
#include "netlist.h"
#include "wifilog.h"
#include "nvm.h"
#include "flash_map.h"
#include "dbg.h"

#define T_SCAN    10000u
#define T_JOIN    20000u           /* join + DHCP */
#define T_CHECK    5000u           /* MAC address and DNS answer */
#define T_DNS_TRY  1200u
#define T_LEAVE    3000u
#define T_PAUSE    3000u
#define DNS_PORT_LOCAL 50053

extern void reboot(void);

enum { J_OFF, J_SCAN, J_JOIN, J_CHECK, J_LEAVE, J_PAUSE, J_UP };

join_ap_t g_ap[JOIN_APS];
uint8_t   g_ap_count;
uint8_t   g_ap_mac[6];
int8_t    g_ap_rssi;
uint8_t   g_ap_dns;
uint8_t   g_join_err;

static const char *s_ssid, *s_psk;
static uint8_t  s_sec, s_st;
static uint32_t s_now, s_deadline, s_since;
static uint8_t  s_scans;         /* scans done in this round */
static uint8_t  s_i;               /* AP being tried */
static int8_t   s_fallback;        /* strongest AP that gave an IP, -1 = none */
static uint8_t  s_relax;           /* second visit to the fallback: take it */
static uint8_t  s_pinned, s_pin[6], s_pin_fail;
static uint8_t  s_got_mac;
static uint32_t s_ip, s_gw, s_dns;
static SOCKET   s_sock = -1;
static uint8_t  s_bound;
static uint32_t s_dns_at;
static uint8_t  s_q[17], s_r[64];

/* ---------------- fixed AP ---------------- */
#define PIN_MAGIC 0x314E4950u      /* "PIN1" */
typedef struct { uint32_t magic; uint8_t mac[6]; uint8_t pad[2]; uint32_t crc; } pin_t;

int join_pin_get(uint8_t mac[6])
{
	const pin_t *p = (const pin_t *)APPIN_BASE;
	if (p->magic != PIN_MAGIC || crc32((const uint8_t *)p, sizeof(*p) - 4) != p->crc) return 0;
	memcpy(mac, p->mac, 6);
	return 1;
}

void join_pin_set(const uint8_t *mac)
{
	pin_t p;
	if (!mac) { nvm_erase_row(APPIN_BASE); return; }
	memset(&p, 0, sizeof(p));
	p.magic = PIN_MAGIC;
	memcpy(p.mac, mac, 6);
	p.crc = crc32((const uint8_t *)&p, sizeof(p) - 4);
	nvm_program(APPIN_BASE, (const uint8_t *)&p, sizeof(p));
}

static int hexd(char c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

int mac_parse(const char *s, int n, uint8_t mac[6])
{
	int i, any = 0;
	if (n != 17) return 0;
	for (i = 0; i < 6; i++) {
		int h = hexd(s[i*3]), l = hexd(s[i*3+1]);
		if (h < 0 || l < 0 || (i < 5 && s[i*3+2] != ':' && s[i*3+2] != '-')) return 0;
		mac[i] = (uint8_t)(h << 4 | l);
		any |= mac[i];
	}
	return any && !(mac[0] & 1);           /* not all 0, not multicast */
}

/* ---------------- DNS check ---------------- */
static void dns_close(void)
{
	if (s_sock >= 0) { close(s_sock); s_sock = -1; }
	s_bound = 0;
}

static void dns_send(void)
{
	/* who serves the root zone? any answer proves the server is reachable */
	static const uint8_t q[17] = { 0x4B,0x34, 1,0, 0,1, 0,0, 0,0, 0,0, 0, 0,2, 0,1 };
	struct sockaddr_in a;
	memcpy(s_q, q, sizeof(q));
	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET; a.sin_port = _htons(53); a.sin_addr.s_addr = s_dns;
	sendto(s_sock, s_q, sizeof(s_q), 0, (struct sockaddr *)&a, sizeof(a));
	s_dns_at = s_now;
}

static void dns_begin(void)
{
	struct sockaddr_in a;
	dns_close();
	if (!s_dns) return;
	s_sock = socket(AF_INET, SOCK_DGRAM, 0);
	if (s_sock < 0) return;
	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET; a.sin_port = _htons(DNS_PORT_LOCAL);
	bind(s_sock, (struct sockaddr *)&a, sizeof(a));
}

/* ---------------- state machine ---------------- */
static void go(uint8_t st, uint32_t ms) { s_st = st; s_deadline = s_now + ms; }

static void scan(void)
{
	g_ap_count = 0; g_net_count = 0; s_scans = 0;
	s_fallback = -1; s_relax = 0;
	memset(g_ap_mac, 0, 6); g_ap_dns = 0;
	MB.state = 4;
	mb_log("wifi: looking for access points");
	go(J_SCAN, T_SCAN);
	if (m2m_wifi_request_scan(M2M_WIFI_CH_ALL) != M2M_SUCCESS) go(J_PAUSE, T_PAUSE);
}

static int only_pin(void) { return s_pinned && s_pin_fail < JOIN_PIN_ROUNDS; }

static void round_failed(void)
{
	if (only_pin()) s_pin_fail++;
	go(J_PAUSE, T_PAUSE);
}

static void try_ap(void)
{
	for (; s_i < g_ap_count; s_i++) {
		if (only_pin() && g_ap[s_i].ch && memcmp(g_ap[s_i].mac, s_pin, 6)) continue;
		mb_log("sta connecting");
		s_got_mac = 0; s_ip = 0;
		if (m2m_wifi_connect((char *)s_ssid, (uint8)strlen(s_ssid), s_sec,
		                     s_sec == M2M_WIFI_SEC_OPEN ? (void *)0 : (void *)s_psk,
		                     g_ap[s_i].ch ? g_ap[s_i].ch : M2M_WIFI_CH_ALL) == M2M_SUCCESS) {
			go(J_JOIN, T_JOIN);
			return;
		}
		g_ap[s_i].res = AP_NO_JOIN;
	}
	if (s_fallback >= 0 && !s_relax) {     /* DNS answered nowhere */
		s_relax = 1; s_i = (uint8_t)s_fallback;
		try_ap();
		return;
	}
	round_failed();
}

static void next_ap(void)
{
	if (s_relax) { round_failed(); return; }
	s_i++;
	try_ap();
}

static void leave(void)
{
	dns_close();
	go(J_LEAVE, T_LEAVE);
	if (m2m_wifi_disconnect() != M2M_SUCCESS) s_deadline = s_now;
}

static void up(void)
{
	dns_close();
	s_st = J_UP;
	s_pin_fail = 0;
	wifilog_ev(WL_UP, g_ap_mac, s_got_mac ? g_ap_rssi : 0, g_ap_dns);
	mb_log(g_ap_dns ? "wifi: connected, DNS answers" : "wifi: connected, no DNS answer");
	net_up(s_ip, s_gw);
}

/* note a result at the AP we really joined: on a shared channel the chip may
   have picked another one than we aimed for */
static void mark(uint8_t res)
{
	int i;
	for (i = 0; s_got_mac && i < g_ap_count; i++)
		if (!memcmp(g_ap[i].mac, g_ap_mac, 6)) { g_ap[i].res = res; return; }
	g_ap[s_i].res = res;
}

static void check(int timeout)
{
	int more, i;
	if (!s_got_mac && !timeout) return;
	if (s_got_mac && only_pin() && memcmp(g_ap_mac, s_pin, 6)) {   /* same channel, other AP */
		wifilog_ev(WL_OTHER_AP, g_ap_mac, 0, 0);
		g_ap[s_i].res = AP_NO_JOIN;
		leave();
		return;
	}
	if (g_ap_dns) { mark(AP_OK); up(); return; }
	if (!timeout && !s_relax) return;
	mark(AP_NO_DNS);
	wifilog_ev(WL_NO_DNS, s_got_mac ? g_ap_mac : g_ap[s_i].mac, 0, 0);
	if (s_fallback < 0) s_fallback = (int8_t)s_i;
	for (more = 0, i = s_i + 1; i < g_ap_count; i++) more |= !only_pin();
	if (s_relax || (!more && s_fallback == (int8_t)s_i)) up();     /* nothing better to try */
	else leave();
}

void join_start(const char *ssid, const char *psk, uint8_t sec)
{
	s_ssid = ssid; s_psk = psk; s_sec = sec;
	s_pinned = (uint8_t)join_pin_get(s_pin);
	s_pin_fail = 0;
	s_since = s_now;
	scan();
}

const char *join_ssid(void) { return s_ssid ? s_ssid : ""; }

void join_scan_ap(const char *ssid, const uint8_t *mac, uint8_t ch, int8_t rssi)
{
	int i;
	if (s_st != J_SCAN || strcmp(ssid, s_ssid)) return;
	for (i = 0; i < g_ap_count; i++) if (!memcmp(g_ap[i].mac, mac, 6)) {
		if (g_ap[i].rssi > rssi) rssi = g_ap[i].rssi;      /* seen before: keep the best, sort again */
		for (g_ap_count--; i < g_ap_count; i++) g_ap[i] = g_ap[i+1];
		break;
	}
	if (g_ap_count == JOIN_APS) {
		if (rssi <= g_ap[JOIN_APS-1].rssi && !(s_pinned && !memcmp(mac, s_pin, 6))) return;
		g_ap_count--;                      /* drop the weakest */
	}
	for (i = g_ap_count; i > 0 && g_ap[i-1].rssi < rssi; i--) g_ap[i] = g_ap[i-1];
	memcpy(g_ap[i].mac, mac, 6);
	g_ap[i].ch = ch; g_ap[i].rssi = rssi; g_ap[i].res = AP_UNTRIED;
	g_ap_count++;
}

void join_scan_done(void)
{
	if (s_st != J_SCAN) return;
	if (++s_scans < JOIN_SCANS && m2m_wifi_request_scan(M2M_WIFI_CH_ALL) == M2M_SUCCESS) {
		go(J_SCAN, T_SCAN);
		return;
	}
	if (!g_ap_count) {
		wifilog_ev(WL_NO_AP, 0, 0, 0);     /* hidden or missed: let the chip look */
		memset(&g_ap[0], 0, sizeof(g_ap[0]));
		g_ap_count = 1;
	}
	s_i = 0;
	try_ap();
}

void join_link_down(void)
{
	switch (s_st) {
	case J_UP:                             /* connection lost: start over */
		wifilog_ev(WL_DOWN, 0, 0, g_join_err);
		net_down();
		s_since = s_now;
		scan();
		break;
	case J_JOIN: case J_CHECK:
		dns_close();
		g_ap[s_i].res = AP_NO_JOIN;
		wifilog_ev(WL_NO_JOIN, g_ap[s_i].mac, 0, g_join_err);
		next_ap();
		break;
	case J_LEAVE:
		next_ap();
		break;
	default: break;
	}
}

void join_ip(uint32_t ip, uint32_t gw, uint32_t dns)
{
	if (s_st == J_UP) { net_up(ip, gw); return; }          /* lease renewed */
	if (s_st != J_JOIN) return;
	s_ip = ip; s_gw = gw; s_dns = dns;
	g_ap_dns = 0;
	go(J_CHECK, T_CHECK);
	m2m_wifi_get_connection_info();
	dns_begin();
}

void join_conn_info(const uint8_t *mac, int8_t rssi)
{
	if (s_st != J_CHECK) return;
	memcpy(g_ap_mac, mac, 6);
	g_ap_rssi = rssi;
	s_got_mac = 1;
	check(0);
}

int join_sock_cb(int8_t sock, uint8_t msg, void *p)
{
	if (s_sock < 0 || sock != s_sock) return 0;
	if (msg == SOCKET_MSG_BIND) {
		if (p && ((tstrSocketBindMsg *)p)->status == 0) {
			s_bound = 1;
			recvfrom(s_sock, s_r, sizeof(s_r), 0);
			dns_send();
		}
	} else if (msg == SOCKET_MSG_RECVFROM) {
		tstrSocketRecvMsg *r = (tstrSocketRecvMsg *)p;
		if (r && r->s16BufferSize >= 12 && s_r[0] == 0x4B && s_r[1] == 0x34 && (s_r[2] & 0x80)) {
			g_ap_dns = 1;
			check(0);
		} else recvfrom(s_sock, s_r, sizeof(s_r), 0);
	}
	return 1;
}

void join_tick(uint32_t ms)
{
	s_now = ms;
	if (s_st == J_OFF || s_st == J_UP) return;
	if (ms - s_since >= JOIN_REBOOT_MS) {
		s_since = ms;
		mb_log("wifi: no connection for 5 min, rebooting");
		wifilog_ev(WL_REBOOT, 0, 0, WLR_NO_CONN);
		reboot();
		return;
	}
	if (s_st == J_CHECK && s_bound && !g_ap_dns && ms - s_dns_at >= T_DNS_TRY) dns_send();
	if ((int32_t)(ms - s_deadline) < 0) return;
	switch (s_st) {
	case J_SCAN:  join_scan_done(); break;
	case J_JOIN:
		g_ap[s_i].res = AP_NO_JOIN;
		wifilog_ev(WL_NO_IP, g_ap[s_i].mac, 0, 0);
		leave();
		break;
	case J_CHECK: check(1); break;
	case J_LEAVE: next_ap(); break;
	case J_PAUSE: scan(); break;
	default: break;
	}
}
