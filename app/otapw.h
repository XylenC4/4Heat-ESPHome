#ifndef OTAPW_H
#define OTAPW_H

#define OTAPW_MIN 8
#define OTAPW_MAX 32

#define OTAPW_DEFAULT "4Heat"      /* valid until an own password is set */

/* Password for uploads and writes, kept in its own flash row. 0 = the default. */
int otapw_is_set(void);
/* 1 = pw[0..n) is the password. */
int otapw_check(const char *pw, int n);
/* Store a new password: 8-32 printable ASCII characters, no spaces; or the
   default, which removes the own one. 1 = saved. */
int otapw_set(const char *pw, int n);

#endif
