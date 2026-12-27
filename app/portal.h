#ifndef PORTAL_H
#define PORTAL_H
#include <stdint.h>

/* ap_mode=1 : open SoftAP config portal (DNS catch-all + HTTP form).
   ap_mode=0 : station mode status/OTA server (HTTP only).            */
void portal_start(uint8_t ap_mode, uint32_t own_ip_le);
/* Close all portal sockets (before an AP teardown / rescan, or link lost). */
void portal_stop(void);
/* Registered as the WINC socket callback. */
void portal_sock_cb(int8_t sock, uint8_t u8Msg, void *pvMsg);
/* Drop (without close) a client slot whose socket id was reused by the WINC. */
void portal_forget_sock(int8_t sock);
int  portal_listening(void);             /* 1 listening, 0 not yet, -1 failed */
/* A firmware upload is running or about to reboot: hands off the staging flash. */
int  portal_ota_busy(void);
/* Periodic: reap client slots that stopped getting socket events. */
void portal_tick(uint32_t ms);

#endif
