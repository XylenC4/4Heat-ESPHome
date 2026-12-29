#ifndef PROBE_H
#define PROBE_H
#include <stdint.h>

/* Probe (/probe): asks the chosen letters with the first ten
   IDs of every thousand (00000-00009, 01000-01009 ... 99000-99009), or every
   ID of a range, and passes every frame that comes back, raw, to the page
   through the page buffer (pagebuf.h); the page keeps them in the browser.
   Answers that repeat the one before (same value, the ID echoed or the same
   frame) are merged into one entry with its first and last ID and a count.
   With the buffer full the probe waits for the page; with no page for 2 min
   it stops. B and J are never asked: with them the module writes to the
   controller. Started on /probe with the upload password. */
#define PROBE_ALLOWED "ACDEFGHIKLMNOPQRSTUVWXYZ"
#define PROBE_DEFAULT "ACEGIRT"        /* the letters known to only read; others can CHANGE
                                         settings (a probe with all letters set 15 settings of a
                                         Clima600 to -256, most likely letter N) */
#define PROBE_PER     10u            /* IDs per thousand */
#define PROBE_BLOCKS  100u           /* thousands: 00 .. 99 */
#define PROBE_PATTERN 0xFFFFFFFFu    /* g_probe_to: no range, the PP000-PP009 pattern */
#define PROBE_RANGE_MAX 5000u        /* IDs per letter in a range */

typedef struct {                     /* one entry, as it goes to the page */
	uint8_t  q;                      /* query letter */
	uint16_t n;                      /* answers merged into this entry */
	uint32_t id, last;               /* first and last query ID */
	char     raw[18];                /* answer frame without 0x08 / 0x0D */
} probeent_t;

extern uint8_t  g_probe_on;
extern uint32_t g_probe_done, g_probe_total;
extern char     g_probe_letters[sizeof(PROBE_ALLOWED)];
extern uint32_t g_probe_from, g_probe_to;   /* the ID range, or to = PROBE_PATTERN */

int        probe_begin(const char *letters, int n, uint32_t from, uint32_t to, uint32_t ms);   /* -1 = bad letters or range */
int        probe_room(void);         /* 1 = the next answer fits in the page buffer */
void       probe_add(char q, uint32_t id, const uint8_t *raw18);
void       probe_end(void);          /* passes the entry being merged */
int        probe_entry(uint32_t seq, probeent_t *e);   /* 0 = not (any more) in the buffer */


/* ---- listen mode (/sniff): every byte the controller sends, nothing sent ----
   Also through the page buffer: one entry per burst (a new one after a gap of
   more than 3 byte times, after 32 bytes or at a line error), with its time. */
#define SN_ERR   0x07u      /* UART: parity, framing, overflow */
#define SN_LOST  0x08u      /* bytes were lost before this one (buffer or queue full) */
#define SN_MAXB  32u
typedef struct { uint32_t ms; uint8_t f, n; uint8_t c[SN_MAXB]; } sniffent_t;   /* ms since the start, flags, bytes */
extern uint8_t  g_sniff_on;
extern uint32_t g_sniff_baud, g_sniff_bytes, g_sniff_lost;
void       sniff_begin(uint32_t baud, uint32_t ms);
void       sniff_add(uint8_t c, uint8_t f, uint32_t now);
void       sniff_tick(uint32_t now);  /* passes a burst once it is over */
void       sniff_end(void);
int        sniff_entry(uint32_t seq, sniffent_t *e);   /* 0 = not (any more) in the buffer */

#endif
