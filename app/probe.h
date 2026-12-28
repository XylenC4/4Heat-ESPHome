#ifndef PROBE_H
#define PROBE_H
#include <stdint.h>

/* Test firmware (branch probe-scan): asks every letter in PROBE_LETTERS with
   the first ten IDs of every thousand (00000-00009, 01000-01009 ... 99000-99009)
   and keeps every frame that comes back, raw, in the other firmware slot (95 KB,
   PROBE_MAX entries). B and J are left out: with them the module writes to the
   controller. Started on /probe with the upload password; /probe.txt lists the
   answers. The other slot is marked invalid first, so 5 presses of the reset
   button cannot start what is written there; the next upload replaces it. */
#define PROBE_LETTERS "ACDEFGHIKLMNOPQRSTUVWXYZ"
#define PROBE_PER     10u            /* IDs per thousand */
#define PROBE_BLOCKS  100u           /* thousands: 00 .. 99 */

typedef struct {                     /* 32 bytes: 8 per flash row */
	uint8_t  magic, q, pad[2];       /* q = query letter */
	uint32_t id;                     /* query ID */
	char     raw[18];                /* answer frame without 0x08 / 0x0D */
	uint8_t  pad2[6];
} probeent_t;

extern uint8_t  g_probe_on;
extern uint32_t g_probe_done, g_probe_total;

void       probe_init(void);         /* boot: count what a previous probe left */
int        probe_begin(void);        /* 0 = an upload is running */
void       probe_add(char q, uint32_t id, const uint8_t *raw18);
void       probe_end(void);          /* write what is left */
uint32_t   probe_count(void);
probeent_t probe_get(uint32_t i);
uint32_t   probe_area(void);         /* flash address of the entries */

#endif
