#ifndef WINC_SOCKET_H
#define WINC_SOCKET_H
#include <stdint.h>

/* The WINC reuses socket ids; the driver gives each accepted connection its
   own session id. Current session of a socket, 0 if the driver has it closed. */
uint16_t sock_session(int8_t s);
/* close() only if the socket still belongs to that session. 1 = closed. */
int      sock_close_session(int8_t s, uint16_t session);

#endif
