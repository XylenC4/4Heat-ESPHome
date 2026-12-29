/* Serial link to the stove controller board.
   Same link as the original module: SERCOM4 USART, PB10 = TX, PB11 = RX,
   9600 baud 8N1, half duplex. Every frame is 20 bytes:
     0x08, letter, 5-digit id, 12-char value, 0x0D   (all ASCII)
   Queries (value all '0'): A = read/write datapoint, I = read-only datapoint,
   C = board identity. The board answers with the next letter (B / J / D).
   E10001 / G10000 / R10000 / T10000 = version, revision, firmware code and
   date, asked once per board (answers F, H, S, U).
   Sending B or J frames WRITES to the stove (J30253..1 switches it on): the
   link sends them only on request (stove_link_write), never on its own.

   Operation: identify the board (C10000 -> D10000 <identity>), then
   - remembered set for this board: poll it round-robin;
   - otherwise discover: query every id of the scan ranges once (read-only:
     A20000-21999, I20000-21999, I30000-30999, I40000-40999, I50000-50999) and
     hand every answer to the datapoints page (scanlog.h, a small buffer: the
     discovery waits while it is full, pauses after 2 min without the page and
     goes on when it is back). The page chooses the set (stove_select()).
   A discovery stops every SCAN_CHUNK ids for a poll round, so Home Assistant
   keeps getting values.
   The identity is re-checked every 10 minutes and whenever the stove comes back
   after not answering; if it is unknown (board does not answer C10000), a set of
   which fewer than half answer for 3 rounds also triggers rediscovery. */
#ifndef STOVE_LINK_H
#define STOVE_LINK_H
#include <stdint.h>

enum { LINK_WAIT, LINK_IDENT, LINK_SCAN, LINK_POLL, LINK_PROBE, LINK_SNIFF };

extern uint8_t  g_link_state;      /* LINK_* */
extern uint8_t  g_link_present;    /* stove answered in the last round/scan */
extern uint16_t g_disc_done, g_disc_total, g_disc_hits;
extern uint8_t  g_disc_truncated;  /* more answering ids than DP_MAX: only a selection is used */
extern uint32_t g_link_rx_frames, g_link_tx_frames;
extern uint16_t g_link_writes_ok, g_link_writes_failed;

/* protocol-level commands (J letter, value 1), same on every board that has them */
#define STOVE_CMD_ON       30253u
#define STOVE_CMD_OFF      30254u
#define STOVE_CMD_UNBLOCK  30255u

void stove_link_init(void);
void stove_link_tick(uint32_t ms);
int  stove_link_in_ranges(uint32_t key);   /* a B or J id the discovery asks for */
int  stove_link_scan_paused(void);  /* discovery waits for the datapoints page */
int  stove_link_known_board(void); /* the set belongs to the connected board, as far as known */
uint32_t stove_link_board(void);   /* identity of the connected board, else of the stored set */
int  stove_link_readonly(void);    /* this board is only read: every write is refused */
/* identification texts of the board: 0 product code, 1 version, 2 revision,
   3 firmware code, 4 firmware date; "" = not answered */
#define BOARD_INFOS 5
const char *stove_link_info(int i);
int stove_link_info_unconfirmed(int i);   /* 1: from an answer with another ID */
int  stove_parse_val(const char *val12, int32_t *out);   /* 0 = not a number */
int  stove_decode(uint32_t key, const char *val12, int32_t *out);
void stove_link_rescan(void);      /* forget nothing yet; rediscover now */
/* the IDs a discovery asks, as text in the page's letters: "B20000-20197 J30000-30255 D10000" */
typedef struct { char q; uint16_t from, to; } range_t;    /* query letter, ids inclusive */
int  stove_link_ranges_parse(const char *t, int n, range_t *o);   /* o 0: only check */
int  stove_link_ranges_text(char *b, int max, const range_t *r, int nr);
int  stove_link_rescan_ranges(const char *t, int n);   /* own list, then rediscover: IDs, <0 refused */
const char *stove_link_preset(int which);            /* 0 Clima600, 1 stoves, 2 everything (returns 0) */
int  stove_link_preset_default(void);                /* by the connected device */
const range_t *stove_link_all_ranges(int *n);
const range_t *stove_link_disc_ranges(int *n);
int  stove_link_sniff(uint32_t baud, uint32_t seconds);   /* listen only: 0 = busy, -1 = bad values */
void stove_link_sniff_stop(void);
uint32_t stove_link_sniff_left(void);
int  stove_link_probe(const char *letters, int n, uint32_t from, uint32_t to);   /* to = PROBE_PATTERN: PP000-PP009 */

/* Queue a write; it goes out between queries, is retried 3x and the board's
   echo updates the value. Allowed: 'B' + a discovered read/write parameter
   (0..999999999), or 'J' + STOVE_CMD_* with value 1. Returns 0 or -1 (refused).
   A board that is no stove (stove_link_readonly) gets none of these. */
int  stove_link_write(char letter, uint32_t id, uint32_t value);
/* One value for the web page: read it now, or write a setting (B) and read it
   back. Every board; only IDs of the discovery list, one at a time.
   0 = started, -1 = busy, -2 = not in the list (or discovery running),
   -3 = not a setting, -4 = outside dp_range(). */
int  stove_link_get(uint32_t key);
int  stove_link_put(uint32_t key, int32_t v);
/* how the last one went: 0 = running, 1 = *v read (put: and as written),
   2 = put: the board shows *v instead, 3 = no answer, 4 = none yet */
int  stove_link_result(uint32_t *key, int32_t *v);
int  dp_range(uint32_t key, int32_t *lo, int32_t *hi);   /* 1 = known range, 0 = only the format's */

#ifdef STOVE_SIM
/* test build only: the UART is replaced by a simulated board.
   Body forms: "OFF" (board silent), "ON", "IDENT <12 chars>" or "IDENT -"
   (no identity answer), "ALL" (answers every id), or a JSON-ish list of
   18-char "Lnnnnnvvvvvvvvvvvv" tokens = the datapoints the board has (B/J). */
int stove_sim_config(const char *body, int len);
#endif

#endif
