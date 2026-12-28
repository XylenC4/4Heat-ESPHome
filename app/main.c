/* Custom SAMW25 firmware - connectivity base.
   Boot -> if stored creds: STA connect, else open SoftAP + captive portal.
   Portal saves creds to flash and reboots into STA. Status/OTA server in STA. */
#include <stdint.h>
#include <string.h>
#include "driver/include/m2m_wifi.h"
#include "driver/include/m2m_types.h"
#include "socket/include/socket.h"
#include "bsp/include/nm_bsp.h"
#include "cfg.h"
#include "nvm.h"
#include "portal.h"
#include "esphome_api.h"
#include "netlist.h"
#include "stove.h"
#include "stove_link.h"
#include "scanlog.h"
#include "wifi_join.h"
#include "wifilog.h"
#include "endpoints.h"
#include "dpname.h"
#include "led.h"
#include "linkcheck.h"
#include "srvcheck.h"
#include "wdt.h"
#include "auth.h"
#include "probe.h"
#include "textlog.h"
#include "dbg.h"
int ota_own_slot(void);
#include "samd21_regs.h"

extern void winc_irq_poll(void);

#define AP_SSID   "4Heat-Setup"
#define AP_IP_LE  0x0101A8C0u        /* 192.168.1.1 little-endian bytes */
#define DRD_ARMED 0xB00710ADu        /* double-reset "armed" magic */
#define DRD_WINDOW_MS 3000u
#ifndef FWVER
#define FWVER 1                       /* build version marker (MB.d0) */
#endif

#ifdef PIN_BLINK
/* Bench test, off by default: build with EXTRA=-DPIN_BLINK=<n> to toggle PA<n>
 * between 3V3 and 0 V once a second, e.g. to find the pin on the P2 header
 * (31 = SWDIO, 30 = SWCLK). Turning a debug pin into a GPIO disconnects SWD
 * until the next reset; a debugger can still attach by holding nRESET low. */
static void pin_blink_tick(uint32_t ms)
{
	static uint32_t last;
	static uint8_t init, on;
	if (!init) {
		PA_PINCFG(PIN_BLINK) = 0;              /* plain GPIO, no peripheral */
		PA_OUTCLR = 1u << PIN_BLINK;
		PA_DIRSET = 1u << PIN_BLINK;
		init = 1; last = ms;
	}
	if (ms - last >= 1000u) {
		last = ms; on ^= 1u;
		if (on) PA_OUTSET = 1u << PIN_BLINK; else PA_OUTCLR = 1u << PIN_BLINK;
	}
}
#endif

static cfg_t   gCfg;
static uint8_t gApMode;
wifi_net_t     g_nets[NET_MAX];
uint8_t        g_net_count;
static volatile uint8_t g_scan_done;
static uint8_t g_scan_idx, g_scan_total;
volatile uint8_t g_rescan;        /* set by portal (GET /rescan) */
/* Survives a pin reset; a second reset within DRD_WINDOW_MS forces setup. */
volatile uint32_t g_drd __attribute__((section(".noinit")));
static uint32_t g_ms;
static uint8_t  g_armed;
static uint32_t g_srv_ip;         /* IP the STA servers run on, 0 = stopped */

/* Scan for nearby networks (STA interface) and cache them, before AP is up. */
static void scan_and_wait(void)
{
	uint32_t ms = 0;
	g_scan_done = 0; g_net_count = 0;
	mb_log("scanning");
	if (m2m_wifi_request_scan(M2M_WIFI_CH_ALL) != M2M_SUCCESS) { g_scan_done = 1; return; }
	while (!g_scan_done && ms < 6000) {
		wdt_kick();
		winc_irq_poll();
		m2m_wifi_handle_events(NULL);
		if (SYST_CSR & SYST_CSR_COUNTFLAG) ms++;
	}
	MB.d1 = g_net_count;
}

static void start_ap(void)
{
	tstrM2MAPConfig ap;
	sint8 ret;
	scan_and_wait();
	memset(&ap, 0, sizeof(ap));
	strcpy((char *)ap.au8SSID, AP_SSID);
	ap.u8ListenChannel = 1;
	ap.u8SecType = M2M_WIFI_SEC_OPEN;
	ap.u8SsidHide = 0;
	ap.au8DHCPServerIP[0]=192; ap.au8DHCPServerIP[1]=168;
	ap.au8DHCPServerIP[2]=1;   ap.au8DHCPServerIP[3]=1;
	ret = m2m_wifi_enable_ap(&ap);
	MB.last_ret=(uint32_t)(int32_t)ret;
	MB.state = (ret==M2M_SUCCESS) ? 3 : 0xE2;
	mb_log(ret==M2M_SUCCESS ? "softap up" : "enable_ap FAIL");
	gApMode = 1;
	portal_start(1, AP_IP_LE);
}

/* Live rescan: drop the AP, scan, bring the AP + portal back up. */
static void do_rescan(void)
{
	uint32_t ms = 0;
	mb_log("rescan: dropping AP");
	portal_stop();
	m2m_wifi_disable_ap();
	while (ms < 400) {           /* let the AP tear down */
		winc_irq_poll(); m2m_wifi_handle_events(NULL);
		if (SYST_CSR & SYST_CSR_COUNTFLAG) ms++;
	}
	start_ap();                  /* scans, then re-enables AP + portal */
}

static void start_sta(void)
{
	MB.state = 4;
	gApMode = 0;
	join_start(gCfg.ssid, gCfg.psk, gCfg.sec);
}

/* wifi_join.c: connected to a usable access point (or its lease was renewed) */
void net_up(uint32_t ip, uint32_t gw)
{
	MB.ip = ip; MB.state = 5;
	link_check_up(gw);
	if (g_srv_ip == ip) return;            /* lease renewed: servers keep running */
	if (g_srv_ip) { portal_stop(); esphome_stop(); }   /* new IP */
	g_srv_ip = ip;
	portal_start(0, ip);
	esphome_start();                       /* ESPHome native API on :6053 */
	srv_check_started(g_ms);
}

/* srvcheck.c: a server did not open */
void net_restart_servers(void)
{
	if (!g_srv_ip) return;
	portal_stop(); esphome_stop();
	portal_start(0, g_srv_ip);
	esphome_start();
	srv_check_started(g_ms);
}

void net_down(void)
{
	/* Close the servers' sockets: opening them again on the next IP while
	   the old ones existed left port 80 dead after a link drop. */
	if (g_srv_ip) { portal_stop(); esphome_stop(); g_srv_ip = 0; }
}

void app_save_creds(const char *ssid, const char *psk, uint8_t sec)
{
	cfg_load(&gCfg);
	memset(gCfg.ssid,0,sizeof(gCfg.ssid));
	memset(gCfg.psk,0,sizeof(gCfg.psk));
	strncpy(gCfg.ssid, ssid, sizeof(gCfg.ssid)-1);
	strncpy(gCfg.psk,  psk,  sizeof(gCfg.psk)-1);
	gCfg.sec = sec;                        /* 1=OPEN, 2=WPA_PSK */
	gCfg.flags |= CFG_FLAG_HAVE_CREDS;
	cfg_save(&gCfg);
	mb_log("creds saved");
}

/* Add a scan result; an access point seen before keeps its best signal.
   When full, the weakest one makes room. */
static void net_add(const tstrM2mWifiscanResult *r)
{
	int i, w = 0;
	for (i = 0; i < g_net_count; i++) {
		if (!memcmp(g_nets[i].mac, r->au8BSSID, 6)) {
			if (r->s8rssi > g_nets[i].rssi) g_nets[i].rssi = r->s8rssi;
			return;
		}
		if (g_nets[i].rssi < g_nets[w].rssi) w = i;
	}
	if (g_net_count < NET_MAX) i = g_net_count++;
	else if (r->s8rssi > g_nets[w].rssi) i = w;
	else return;
	strncpy(g_nets[i].ssid, (const char *)r->au8SSID, 32);
	g_nets[i].ssid[32] = 0;
	memcpy(g_nets[i].mac, r->au8BSSID, 6);
	g_nets[i].ch = r->u8ch;
	g_nets[i].rssi = r->s8rssi;
	g_nets[i].auth = r->u8AuthType;
}

static void wifi_cb(uint8 u8MsgType, void *pvMsg)
{
	MB.wifi_evt = u8MsgType;
	switch (u8MsgType) {
	case M2M_WIFI_RESP_CON_STATE_CHANGED: {
		tstrM2mWifiStateChanged *p=(tstrM2mWifiStateChanged*)pvMsg;
		if (gApMode) break;                /* AP: client assoc/disassoc - ignore */
		MB.conn_state = p->u8CurrState;
		if (p->u8CurrState==M2M_WIFI_CONNECTED) mb_log("sta link up");
		else {
			mb_log("sta link down");
			g_join_err = p->u8ErrCode;
			join_link_down();
		}
	} break;
	case M2M_WIFI_RESP_SCAN_DONE: {
		g_scan_total = m2m_wifi_get_num_ap_found();
		g_scan_idx = 0;
		if (g_scan_total > 0) m2m_wifi_req_scan_result(0);
		else { g_scan_done = 1; join_scan_done(); }
	} break;
	case M2M_WIFI_RESP_SCAN_RESULT: {
		tstrM2mWifiscanResult *r = (tstrM2mWifiscanResult*)pvMsg;
		if (r) join_scan_ap((char *)r->au8SSID, r->au8BSSID, r->u8ch, r->s8rssi);
		if (r && r->au8SSID[0]) net_add(r);
		if (++g_scan_idx < g_scan_total) m2m_wifi_req_scan_result(g_scan_idx);
		else { g_scan_done = 1; join_scan_done(); }
	} break;
	case M2M_WIFI_REQ_DHCP_CONF: {
		uint8 *ip=(uint8*)pvMsg;
		uint32_t iple;
		if (gApMode) break;                /* AP: a client got a lease - not us */
		iple = ip[0]|(ip[1]<<8)|(ip[2]<<16)|((uint32_t)ip[3]<<24);
		mb_log("sta got ip");
		join_ip(iple, ((tstrM2MIPConfig *)pvMsg)->u32Gateway, ((tstrM2MIPConfig *)pvMsg)->u32DNS);
	} break;
	case M2M_WIFI_RESP_CONN_INFO: {
		tstrM2MConnInfo *c = (tstrM2MConnInfo *)pvMsg;
		if (!gApMode && c) join_conn_info(c->au8MACAddress, c->s8RSSI);
	} break;
	case M2M_WIFI_RESP_CURRENT_RSSI:
		if (!gApMode && pvMsg && MB.state == 5) {
			g_ap_rssi = *(sint8 *)pvMsg;
			wifilog_rssi(g_ap_rssi);
		}
		break;
	default: break;
	}
}

extern void ota_tick(uint32_t ms);

int main(void)
{
	tstrWifiInitParam param;
	sint8 ret;
	uint32_t t=0;

	mb_init(); MB.d0 = FWVER; mb_log("boot"); MB.state=1;
	wifilog_init(PM_RCAUSE, ota_own_slot());
	link_check_init();         /* reboot count kept across our own reboots */
	srv_check_init();
	wdt_init();               /* ~8 s watchdog: auto-reset if we ever hang */
	nvm_init();
	scanlog_init();           /* list of the last discovery */
	textlog_init();           /* its text answers (identity letters) */
	probe_init();             /* answers of a previous probe or listen run */
	ep_init();                /* their repeats and change log */
	dpname_move();
	dpname_init();
	stove_init();             /* remembered stove datapoints -> entities at boot */
	led_init();               /* board LEDs off */
	stove_link_init();        /* serial link to the stove board (SERCOM4) */

	nm_bsp_init();            /* configure WINC reset/chip-enable/wake pins */
	MB.state=0x10; mb_log("bsp init");

	memset(&param,0,sizeof(param));
	param.pfAppWifiCb = wifi_cb;
	ret = m2m_wifi_init(&param);
	MB.last_ret=(uint32_t)(int32_t)ret;
	if (ret!=M2M_SUCCESS){ mb_log("wifi_init FAIL"); MB.state=0xE1; for(;;) winc_irq_poll(); }
	MB.state=2; mb_log("wifi_init ok");
	{	/* DHCP hostname, shown by the router; the chip's default is WINC-xx-yy */
		static const char name[] = "4Heat-ESPHome";
		if (m2m_wifi_set_device_name((uint8 *)name, sizeof(name) - 1) != M2M_SUCCESS) mb_log("device name FAIL");
	}

	socketInit();
	registerSocketCallback((tpfAppSocketCb)portal_sock_cb, 0);

	{
		int force_cfg = 0;
		/* Only a real reset-button press (external reset) counts toward the
		   double-press -> setup gesture; watchdog/power-on/reboot resets do not. */
		if ((PM_RCAUSE & PM_RCAUSE_EXT) && g_drd == DRD_ARMED) {
			g_drd = 0; force_cfg = 1; mb_log("double-reset: setup");
		} else {
			g_drd = DRD_ARMED; g_armed = 1; g_ms = 0;
		}
		MB.d3 = force_cfg;

		if (!force_cfg && cfg_load(&gCfg) &&
		    (gCfg.flags & CFG_FLAG_HAVE_CREDS) && gCfg.ssid[0]) {
			mb_log("have creds");
			start_sta();
		} else {
			mb_log("no creds -> AP");
			start_ap();
		}
	}

	for (;;) {
		wdt_kick();
		winc_irq_poll();
		m2m_wifi_handle_events(NULL);
		if (SYST_CSR & SYST_CSR_COUNTFLAG) g_ms++;
		if (g_armed && g_ms > DRD_WINDOW_MS) { g_drd = 0; g_armed = 0; }
		if (g_rescan && gApMode) { g_rescan = 0; do_rescan(); }
		stove_link_tick(g_ms);
		auth_tick(g_ms);
		esphome_tick(g_ms);
		portal_tick(g_ms);
		ota_tick(g_ms);
		led_tick(g_ms);
		wifilog_tick(g_ms, !gApMode && MB.state == 5);
		if (!gApMode) { join_tick(g_ms); link_check_tick(g_ms); if (MB.state == 5) srv_check_tick(g_ms); }
#ifdef PIN_BLINK
		pin_blink_tick(g_ms);
#endif
		MB.tick = t++;
	}
}
