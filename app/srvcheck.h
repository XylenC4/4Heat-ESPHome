/* Are the web server (:80) and the Home Assistant API (:6053) really there? */
#ifndef SRVCHECK_H
#define SRVCHECK_H
#include <stdint.h>

void srv_check_init(void);               /* once at boot */
void srv_check_started(uint32_t ms);     /* both servers were (re)opened */
void srv_check_tick(uint32_t ms);        /* main loop, while connected to Wi-Fi */
void srv_check_ha(uint32_t ms);          /* Home Assistant subscribed or sent something */
#endif
