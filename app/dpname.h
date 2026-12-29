#ifndef DPNAME_H
#define DPNAME_H
#include <stdint.h>
/* Name, unit and limits the user gave datapoints of the ESPHome set, in flash
   (DPNAME_BASE). Each part is optional; without, the table (dpinfo.c) counts. */
#define DPNAME_LEN 32              /* bytes of UTF-8 */
#define DPUNIT_LEN 10
#define DPNAME_MAX 128
void        dpname_move(void);                 /* boot, once: take over names from the old place */
void        dpname_init(void);
const char *dpname_get(uint32_t key);                     /* 0 = none */
const char *dpname_unit(uint32_t key);                    /* 0 = none */
int         dpname_lim(uint32_t key, int32_t *lo, int32_t *hi);   /* 1 = own limits (raw values) */
/* all empty removes them. 0 = ok, -1 = not usable, -2 = no free place */
int         dpname_set_meta(uint32_t key, const char *s, int n, const char *u, int un, int lim, int32_t lo, int32_t hi);
#endif
