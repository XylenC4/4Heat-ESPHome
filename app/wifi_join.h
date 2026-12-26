/* Joining the home network when several access points share its name.

   - Scan JOIN_SCANS times and merge (one scan can miss a weak AP), keep the access points (APs) with our SSID, strongest first.
   - A fixed AP (MAC address, set by the user) is the only one tried. If it is
     not found or can't be joined in JOIN_PIN_ROUNDS rounds, all are tried, so
     a replaced AP can't lock the module out.
   - Join one after the other; the first where the DNS server answers is used.
     If it answers nowhere, the strongest AP that gave us an IP is used.
   - No connection JOIN_REBOOT_MS after the start: reboot (resets the Wi-Fi
     chip) and start over.

   The Wi-Fi chip can only be told a channel, not a MAC address. With several
   APs of the same name on one channel the chip chooses; the MAC address is
   checked after joining, so a fixed AP may need a few attempts or fail. */
#ifndef WIFI_JOIN_H
#define WIFI_JOIN_H
#include <stdint.h>

#define JOIN_APS         6
#define JOIN_PIN_ROUNDS  3
#define JOIN_SCANS       3
#define JOIN_REBOOT_MS   300000u

typedef struct {
	uint8_t mac[6];
	uint8_t ch;
	int8_t  rssi;
	uint8_t res;               /* AP_* result of the last attempt */
} join_ap_t;
enum { AP_UNTRIED, AP_NO_JOIN, AP_NO_DNS, AP_OK };

extern join_ap_t g_ap[JOIN_APS];
extern uint8_t   g_ap_count;
extern uint8_t   g_ap_mac[6];      /* AP we are connected to (all 0 = unknown) */
extern int8_t    g_ap_rssi;
extern uint8_t   g_ap_dns;         /* its DNS server answered */

void join_start(const char *ssid, const char *psk, uint8_t sec);
extern uint8_t g_join_err;             /* chip's error code, set before join_link_down() */
const char *join_ssid(void);
void join_tick(uint32_t ms);
/* events from the Wi-Fi driver */
void join_scan_ap(const char *ssid, const uint8_t *mac, uint8_t ch, int8_t rssi);
void join_scan_done(void);
void join_link_down(void);
void join_ip(uint32_t ip, uint32_t gw, uint32_t dns);
void join_conn_info(const uint8_t *mac, int8_t rssi);
int  join_sock_cb(int8_t sock, uint8_t msg, void *p);   /* 1 = was ours */

/* provided by main.c: the network is usable / gone */
void net_up(uint32_t ip, uint32_t gw);
void net_down(void);

/* fixed AP, kept in its own flash row */
int  join_pin_get(uint8_t mac[6]);          /* 1 = set */
void join_pin_set(const uint8_t *mac);      /* 0 = automatic */
int  mac_parse(const char *s, int n, uint8_t mac[6]);   /* 1 = ok */

#endif
