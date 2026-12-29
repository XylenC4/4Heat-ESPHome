/* ESPHome native API server (plaintext) for Home Assistant.
   Listens on TCP 6053. Share the single WINC socket callback with portal.c:
   portal_sock_cb delegates here when esphome_owns(sock) is true.
   Entities = Firmware update + one sensor per learned stove datapoint (stove.h). */
#ifndef ESPHOME_API_H
#define ESPHOME_API_H
#include <stdint.h>

/* Start the API server (call once STA has an IP). */
void esphome_renamed(void);        /* names changed: clients re-read them a little later */
void esphome_start(void);
/* Close the API listener and all clients (link lost). */
void esphome_stop(void);
/* True if this socket is the API listener or one of its clients. */
int  esphome_owns(int8_t sock);
/* Socket-event handler for API sockets (called by portal_sock_cb). */
void esphome_sock_cb(int8_t sock, uint8_t u8Msg, void *pvMsg);
/* Periodic work: push changed datapoint values to subscribers, and drop
   clients when the learned datapoint set changed. ms = millisecond tick. */
void esphome_tick(uint32_t ms);
/* Drop (without close) a client slot whose socket id was reused by the WINC. */
int  esphome_ready(void);
void esphome_web_changed(void);    /* web interface switch changed on the page */
int  esphome_clients(void);          /* connected + subscribed clients */
int  esphome_listening(void);        /* 1 listening, 0 not yet, -1 failed */            /* accepting Home Assistant connections */
void esphome_forget_sock(int8_t sock);

void esphome_drop_all(void);   /* e.g. after the encryption key changed */

#endif
