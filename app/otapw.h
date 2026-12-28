#ifndef OTAPW_H
#define OTAPW_H
#include <stdint.h>

#define OTAPW_MIN 8
#define OTAPW_MAX 32

#define OTAPW_DEFAULT "4Heat"      /* opens only the password page, until an own one is set */

/* The password of the web pages, uploads and writes, in its own flash row as a
   salted SHA-256 (repeated OTAPW_ROUNDS times; guessing over the network is held back by the lockout, see auth.h). A password stored by 1.13 and
   older (plain) is still taken. 0 = none set: the default is in use. */
int otapw_is_set(void);
/* 1 = pw[0..n) is the password (the default while none is set). */
int otapw_check(const char *pw, int n);
/* Store a new password: 8-32 printable ASCII characters, no spaces, not the
   default. salt: 16 random bytes. 1 = saved. */
int otapw_set(const char *pw, int n, const uint8_t salt[16]);
/* 1 = the password is acceptable as a new one */
int otapw_ok(const char *pw, int n);

#endif
