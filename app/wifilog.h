#pragma once
#include <stdint.h>
/* Wi-Fi log: what happened to the connection, to tell a weak signal from a
   hung chip or web server. Shown on /wifi, as text on /wifilog.txt.

   - events (drops, failed joins, lost pings, restarts), WL_EVENTS newest;
   - one sample per WL_SLOT_S: signal, gateway pings, web requests. */
#define WL_EVENTS  80
#define WL_SAMPLES 180
#define WL_SLOT_S  120u           /* 180 * 2 min = 6 h */

enum {
	WL_BOOT = 1,    /* v = PM_RCAUSE */
	WL_UP,          /* mac, rssi, v = DNS answers */
	WL_DOWN,        /* v = error code of the chip */
	WL_NO_AP,       /* scans found no access point of our network */
	WL_NO_JOIN,     /* mac, v = error code */
	WL_NO_IP,       /* mac: joined or not, no IP in time */
	WL_NO_DNS,      /* mac */
	WL_OTHER_AP,    /* mac: not the fixed one */
	WL_PING_LOST,   /* v = in a row */
	WL_PING_BACK,
	WL_REFUSED,     /* chip refused a command */
	WL_REBOOT,      /* v = WLR_* */
};
enum { WLR_GATEWAY = 1, WLR_REFUSED, WLR_NO_IP, WLR_NO_CONN, WLR_USER, WLR_SERVERS, WLR_HA_SILENT,
       WLR_UPDATE0, WLR_UPDATE1,     /* firmware update, started next in BOOT0 / BOOT1 */
       WLR_SETTINGS };               /* WLR_USER: upload or settings, by firmware before 1.12.2 */

uint32_t wifilog_now(void);              /* log clock: seconds, goes on over restarts */
void wifilog_init(uint8_t rcause, int slot);   /* slot: 0 / 1 = BOOT0 / BOOT1 */
void wifilog_tick(uint32_t ms, int connected);
void wifilog_ev(uint8_t type, const uint8_t *mac, int8_t rssi, uint8_t v);
void wifilog_rssi(int8_t rssi);
void wifilog_ping(int ok, uint32_t rtt);
void wifilog_web(int answered);          /* 0 = connection accepted, 1 = page sent */
/* Text into b (max >= 512); *pos: 0 = start, -1 = that was the last piece. */
int  wifilog_fill(char *b, int max, int32_t *pos);
