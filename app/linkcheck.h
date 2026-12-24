/* Wi-Fi link health check: pings the gateway, reboots when the link is dead. */
#ifndef LINKCHECK_H
#define LINKCHECK_H
#include <stdint.h>

void link_check_init(void);              /* once at boot */
void link_check_up(uint32_t gw_le);      /* STA got an IP; gateway from DHCP */
void link_check_tick(uint32_t ms);       /* main loop */
#endif
