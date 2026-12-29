#ifndef SCANLOG_H
#define SCANLOG_H
#include <stdint.h>

/* Every answer of the last discovery (key + raw 12-character value), kept in
   its own flash area (26 KB: 2 bytes per answer, 8 more for one that is not 0;
   about 13 KB for 5200 answers): far more than fits in RAM. Firmware uploads
   do not touch it, except with a bootloader from before 1.11.0; the next
   discovery fills it again. */
typedef struct { uint32_t key; char val[12]; } scanent_t;

void     scanlog_init(void);              /* boot: is there a complete list? */
void     scanlog_begin(void);
/* Call only while the stove is silent: writing flash stops the CPU for ~15 ms. */
void     scanlog_add(uint32_t key, const char *val12);
int      scanlog_end(void);               /* 1 = complete list stored */
void     scanlog_upload(uint32_t end);     /* an upload up to this address starts: drop the list if it is in the way */
uint32_t scanlog_count(void);             /* entries readable now */
uint32_t scanlog_key(uint32_t i);          /* faster than scanlog_get(i).key */
scanent_t scanlog_get(uint32_t i);
int32_t  scanlog_find(uint32_t key);      /* index, or -1 */

#endif
