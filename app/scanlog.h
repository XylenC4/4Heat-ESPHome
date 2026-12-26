#ifndef SCANLOG_H
#define SCANLOG_H
#include <stdint.h>

/* Every answer of the last discovery (key + raw 12-character value), kept in
   the OTA staging flash: far more than fits in RAM. It survives a firmware
   upload if both fit there (8 bytes per answer: 5197 answers leave 80 KB);
   otherwise the next discovery fills it again. */
typedef struct { uint32_t key; char val[12]; } scanent_t;

void     scanlog_init(void);              /* boot: is there a complete list? */
void     scanlog_begin(void);
/* Call only while the stove is silent: writing flash stops the CPU for ~15 ms. */
void     scanlog_add(uint32_t key, const char *val12);
int      scanlog_end(void);               /* 1 = complete list stored */
void     scanlog_upload(uint32_t len);     /* an upload of len bytes starts: drop the list if it is in the way */
uint32_t scanlog_count(void);             /* entries readable now */
uint32_t scanlog_key(uint32_t i);          /* faster than scanlog_get(i).key */
scanent_t scanlog_get(uint32_t i);
int32_t  scanlog_find(uint32_t key);      /* index, or -1 */

#endif
