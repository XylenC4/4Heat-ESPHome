#ifndef PROBE_H
#define PROBE_H
#include <stdint.h>

/* Probe (/probe): asks the chosen letters with the first ten
   IDs of every thousand (00000-00009, 01000-01009 ... 99000-99009), or every
   ID of a range, and keeps
   every frame that comes back, raw, in the other firmware slot (95 KB).
   Answers that repeat the one before (same value, the ID echoed or the same
   frame) are merged into one entry with its first and last ID and a count.
   B and J are never asked: with them the module writes to the controller.
   Started on /probe with the upload password; /probe.txt lists the answers.
   The other slot is marked invalid first, so 5 presses of the reset button
   cannot start what is written there; the next upload replaces it. */
#define PROBE_ALLOWED "ACDEFGHIKLMNOPQRSTUVWXYZ"
#define PROBE_DEFAULT "ACEGIRT"        /* the letters known to only read; others can CHANGE
                                         settings (a probe with all letters set 15 settings of a
                                         Clima600 to -256, most likely letter N) */
#define PROBE_PER     10u            /* IDs per thousand */
#define PROBE_BLOCKS  100u           /* thousands: 00 .. 99 */
#define PROBE_PATTERN 0xFFFFFFFFu    /* g_probe_to: no range, the PP000-PP009 pattern */
#define PROBE_RANGE_MAX 5000u        /* IDs per letter in a range */

typedef struct {                     /* 32 bytes: 8 per flash row */
	uint8_t  magic, q;               /* q = query letter */
	uint16_t n;                      /* answers merged into this entry */
	uint32_t id, last;               /* first and last query ID */
	char     raw[18];                /* answer frame without 0x08 / 0x0D */
	uint8_t  pad[2];
} probeent_t;

extern uint8_t  g_probe_on;
extern uint32_t g_probe_done, g_probe_total;
extern char     g_probe_letters[sizeof(PROBE_ALLOWED)];
extern uint32_t g_probe_from, g_probe_to;   /* the ID range, or to = PROBE_PATTERN */

void       probe_init(void);         /* boot: count what a previous probe left */
int        probe_begin(const char *letters, int n, uint32_t from, uint32_t to);   /* 0 = upload running, -1 = bad letters or range */
void       probe_add(char q, uint32_t id, const uint8_t *raw18);
void       probe_end(void);          /* write what is left */
uint32_t   probe_count(void);        /* entries, the one being merged included */
probeent_t probe_get(uint32_t i);
uint32_t   probe_area(void);         /* flash address of the entries */


/* ---- listen mode (/sniff): every byte the controller sends, nothing sent ----
   Kept in the same area as the probe answers (which it replaces): 4 bytes per byte
   received, entry 0 holds the baud rate. */
typedef struct { uint16_t dt; uint8_t c, f; } sniffent_t;  /* ms since the byte before, byte, flags */
#define SN_ERR   0x07u      /* UART: parity, framing, overflow */
#define SN_LOST  0x08u      /* bytes were lost before this one (queue full) */
#define SN_HEAD  0x10u      /* entry 0: dt = baud / 100 */
extern uint8_t  g_sniff_on;
extern uint32_t g_sniff_baud;
int        sniff_begin(uint32_t baud);    /* 0 = upload running */
void       sniff_add(uint8_t c, uint8_t f, uint32_t now);
void       sniff_end(void);
uint32_t   sniff_count(void);              /* bytes, the header not counted */
sniffent_t sniff_get(uint32_t i);          /* byte i */
uint32_t   sniff_max(void);

#endif
