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
#include "led.h"
#include "linkcheck.h"
#include "wdt.h"
#include "dbg.h"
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
	sint8 ret;
	void *auth = (gCfg.sec==M2M_WIFI_SEC_OPEN) ? (void*)0 : (void*)gCfg.psk;
	MB.state = 4;
	mb_log("sta connecting");
	ret = m2m_wifi_connect(gCfg.ssid, (uint8)strlen(gCfg.ssid),
	                       gCfg.sec, auth, M2M_WIFI_CH_ALL);
	MB.last_ret=(uint32_t)(int32_t)ret;
	gApMode = 0;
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
			/* Close the servers' sockets: opening them again on the next IP
			   while the old ones existed left port 80 dead after a link drop. */
			if (g_srv_ip) { portal_stop(); esphome_stop(); g_srv_ip = 0; }
			mb_log("sta link down");
			start_sta();
		}
	} break;
	case M2M_WIFI_RESP_SCAN_DONE: {
		g_scan_total = m2m_wifi_get_num_ap_found();
		g_scan_idx = 0; g_net_count = 0;
		if (g_scan_total > 0) m2m_wifi_req_scan_result(0);
		else g_scan_done = 1;
	} break;
	case M2M_WIFI_RESP_SCAN_RESULT: {
		tstrM2mWifiscanResult *r = (tstrM2mWifiscanResult*)pvMsg;
		if (r && g_net_count < NET_MAX && r->au8SSID[0]) {
			strncpy(g_nets[g_net_count].ssid, (char*)r->au8SSID, 32);
			g_nets[g_net_count].ssid[32] = 0;
			g_nets[g_net_count].rssi = r->s8rssi;
			g_nets[g_net_count].auth = r->u8AuthType;
			g_net_count++;
		}
		if (++g_scan_idx < g_scan_total) m2m_wifi_req_scan_result(g_scan_idx);
		else g_scan_done = 1;
	} break;
	case M2M_WIFI_REQ_DHCP_CONF: {
		uint8 *ip=(uint8*)pvMsg;
		uint32_t iple;
		if (gApMode) break;                /* AP: a client got a lease - not us */
		iple = ip[0]|(ip[1]<<8)|(ip[2]<<16)|((uint32_t)ip[3]<<24);
		MB.ip=iple; MB.state=5;
		mb_log("sta got ip");
		link_check_up(((tstrM2MIPConfig *)pvMsg)->u32Gateway);
		if (g_srv_ip == iple) break;       /* lease renewed: servers keep running */
		if (g_srv_ip) { portal_stop(); esphome_stop(); }   /* new IP */
		g_srv_ip = iple;
		portal_start(0, iple);
		esphome_start();           /* ESPHome native API on :6053 */
	} break;
	default: break;
	}
}

int main(void)
{
	tstrWifiInitParam param;
	sint8 ret;
	uint32_t t=0;

	mb_init(); MB.d0 = FWVER; mb_log("boot"); MB.state=1;
	link_check_init();         /* reboot count kept across our own reboots */
	wdt_init();               /* ~8 s watchdog: auto-reset if we ever hang */
	nvm_init();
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
		esphome_tick(g_ms);
		portal_tick(g_ms);
		led_tick(g_ms);
		if (!gApMode) link_check_tick(g_ms);
#ifdef PIN_BLINK
		pin_blink_tick(g_ms);
#endif
		MB.tick = t++;
	}
}
