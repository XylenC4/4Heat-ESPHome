/* Cached Wi-Fi scan results, filled at boot (STA scan) before the SoftAP
   comes up, and rendered into the setup portal's network dropdown. */
#ifndef NETLIST_H
#define NETLIST_H
#include <stdint.h>

#define NET_MAX 12
typedef struct {
	char    ssid[33];
	int8_t  rssi;
	uint8_t auth;      /* M2M_WIFI_SEC_* : 1=open */
} wifi_net_t;

extern wifi_net_t g_nets[NET_MAX];
extern uint8_t    g_net_count;

#endif
