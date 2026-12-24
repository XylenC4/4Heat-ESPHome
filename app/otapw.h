#ifndef OTAPW_H
#define OTAPW_H

#define OTAPW_MIN 8
#define OTAPW_MAX 32

/* Password for firmware uploads, kept in its own flash row. */
int otapw_is_set(void);
/* 1 = pw[0..n) is the stored password (never when none is set). */
int otapw_check(const char *pw, int n);
/* Store a new password: 8-32 printable ASCII characters, no spaces. 1 = saved. */
int otapw_set(const char *pw, int n);

#endif
