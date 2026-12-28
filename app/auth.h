#ifndef AUTH_H
#define AUTH_H
#include <stdint.h>

/* Login for the web pages: every page and list needs a session (cookie "s",
   given by POST /login) or the password in the X-OTA-Password header (scripts).

   Wrong passwords: from one IP address the first AUTH_FREE are free, then it is
   locked for 30 s, doubled with every further mistake (at most 1 h); more than
   AUTH_GLOBAL wrong ones in 10 min from anywhere lock all password checks for
   10 min (sessions that exist keep working). A right password clears the IP.

   While the default password is in use, it opens only the password page
   (AUTH_CHANGE): it must be replaced before anything else works. */
#define AUTH_FREE      5
#define AUTH_GLOBAL   30
#define AUTH_SESSIONS  4
#define AUTH_IDLE_MS  (12u * 3600u * 1000u)    /* a session ends after 12 h unused */

enum { AUTH_NONE = 0, AUTH_OK = 1, AUTH_CHANGE = 2 };

void     auth_tick(uint32_t ms);
void     auth_mix(uint32_t x);                    /* entropy for the session tokens */
void     auth_random(uint8_t out[16]);            /* e.g. a salt */
/* Password from ip: AUTH_OK / AUTH_CHANGE (the default, still in use) /
   AUTH_NONE (wrong); -s = locked for s more seconds (not checked). */
int      auth_password(uint32_t ip, const char *pw, int n);
uint32_t auth_locked(uint32_t ip);                /* seconds the ip still waits */
/* New session; writes its 32 hex characters to tok. */
void     auth_session_new(int level, char tok[32]);
/* Session of a "Cookie:" header value: AUTH_NONE / AUTH_OK / AUTH_CHANGE. */
int      auth_session(const char *cookie, int n);
void     auth_session_end(const char *cookie, int n);
void     auth_session_end_all(void);              /* the password changed */

#endif
