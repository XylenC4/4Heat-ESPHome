/* Networks found by the last scan(s), one entry per access point: at boot
   before the setup hotspot comes up (its network dropdown), and before joining
   the home network (several scans merged, shown on /wifi). */
#ifndef NETLIST_H
#define NETLIST_H
#include <stdint.h>

#define NET_MAX 24
typedef struct {
	char    ssid[33];
	uint8_t mac[6];
	uint8_t ch;
	int8_t  rssi;      /* best of the scans */
	uint8_t auth;      /* M2M_WIFI_SEC_* : 1=open */
} wifi_net_t;

extern wifi_net_t g_nets[NET_MAX];
extern uint8_t    g_net_count;

#endif
