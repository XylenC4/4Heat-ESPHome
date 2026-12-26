#ifndef ENDPOINTS_H
#define ENDPOINTS_H
#include <stdint.h>
#include "scanlog.h"
/* All endpoints of the last discovery (scanlog.c) and what their values did.

   Repeats: some boards ignore the high part of a read-only ID. All J IDs are
   then only 256 values: J30000-J30255, repeated every 256 IDs, in J4xxxx as
   binary digits and in J5xxxx times 100. Only the first ones are watched.

   Change log: for every endpoint whose value changed, the last EP_VALUES
   different values, how often each occurred and when last, and the number of
   changes. In RAM: kept over restarts and uploads, not over a power cut. */
#define EP_VALUES 5
#define EP_POOL   218              /* values of all endpoints together */

void     ep_init(void);                       /* boot, after scanlog_init() */
void     ep_list_gone(void);                  /* a discovery started */
void     ep_list_ready(void);                 /* a discovery finished */
uint32_t ep_canon(uint32_t key);              /* the endpoint this one repeats, or key itself */
int      ep_value(const scanent_t *e, uint32_t *v);   /* newest value; 0 = not a number */
int      ep_changed(uint32_t key);            /* its value changed since the log began */
uint32_t ep_next(uint16_t *i);                /* next endpoint to watch from list index *i, 0 = end */
void     ep_seen(uint32_t key, int32_t v);    /* the stove answered */
/* Changed endpoints as text: "id;changes;value,times,seconds ago;..." newest
   value first, "-" = not since the log began. *pos as in wifilog_fill(). */
int      ep_changes_fill(char *b, int max, int32_t *pos);
#endif
