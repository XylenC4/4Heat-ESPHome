#ifndef DPNAME_H
#define DPNAME_H
#include <stdint.h>
/* Names given to endpoints by the user, in flash (8 KiB below the staging area). */
#define DPNAME_LEN 32              /* bytes of UTF-8 */
#define DPNAME_MAX 128
void        dpname_move(void);                 /* boot, once: take over names from the old place */
void        dpname_init(void);
const char *dpname_get(uint32_t key);                     /* 0 = none */
/* n = 0 removes the name. 0 = ok, -1 = not a usable name, -2 = no free place */
int         dpname_set(uint32_t key, const char *s, int n);
#endif
