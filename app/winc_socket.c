/* The vendor socket driver plus access to its private session ids.
   Built instead of socket.c (see build.sh): the vendor file is fetched, not
   part of this repo, and its socket table type is private to it. */
#include "socket/source/socket.c"
#include "winc_socket.h"

uint16_t sock_session(int8_t s)
{
	if (s < 0 || s >= MAX_SOCKET || !gastrSockets[s].bIsUsed) return 0;
	return gastrSockets[s].u16SessionID;
}

int sock_close_session(int8_t s, uint16_t session)
{
	if (!session || sock_session(s) != session) return 0;
	close(s);
	return 1;
}
