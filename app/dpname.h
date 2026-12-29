#ifndef DPNAME_H
#define DPNAME_H
#include <stdint.h>
/* Name, unit, limits and update interval the user gave datapoints of the
   ESPHome set, and whether it is bitwise, in flash (DPNAME_BASE). Each part is optional; without, the
   table (dpinfo.c) counts, and the datapoint is asked in every poll round. */
#define DPNAME_LEN 32              /* bytes of UTF-8 */
#define DPUNIT_LEN 10
#define DPNAME_MAX 128
#define DPIV_MAX   65535u          /* seconds, about 18 h */
void        dpname_move(void);                 /* boot, once: take over names from the old place */
void        dpname_init(void);
const char *dpname_get(uint32_t key);                     /* 0 = none */
const char *dpname_unit(uint32_t key);                    /* 0 = none */
int         dpname_lim(uint32_t key, int32_t *lo, int32_t *hi);   /* 1 = own limits (raw values) */
uint32_t    dpname_iv(uint32_t key);                      /* update interval in s, 0 = every round */
int         dpname_bitx(uint32_t key);                    /* 1 = bitwise the other way than the table (stove_bitwise()) */
/* all empty removes them. 0 = saved, 1 = saved, only the interval changed (Home
   Assistant needs no new entity list), -1 = not usable, -2 = no free place */
int         dpname_set_meta(uint32_t key, const char *s, int n, const char *u, int un, int lim, int32_t lo, int32_t hi, uint32_t iv, int bitx);
#endif
