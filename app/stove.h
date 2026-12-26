/* Stove datapoint store.
   The set of datapoints ("endpoints") the stove answers is discovered at runtime
   by stove_link.c -- nothing is hardcoded. The set is persisted in flash together
   with the identity of the controller board it was discovered on, so the
   published entities survive power cycles; values are live (RAM only).
   A different board (other identity, or most stored datapoints no longer
   answering) makes the link rediscover and replace the set. */
#ifndef STOVE_H
#define STOVE_H
#include <stdint.h>

#define DP_MAX 128

/* datapoint key: response letter (B = read/write, J = read-only) in bits 24..31,
   numeric id in the low bits. Used directly as the ESPHome entity key, so it is
   stable across reboots. */
#define DP_KEY(letter, id)  (((uint32_t)(uint8_t)(letter) << 24) | ((uint32_t)(id) & 0xFFFFFFu))
#define DP_LETTER(key)      ((char)((key) >> 24))
#define DP_ID(key)          ((uint32_t)(key) & 0xFFFFFFu)

typedef struct {
	uint32_t key;
	int32_t  val;      /* raw value, no scaling (saturated to int32)  */
	uint8_t  valid;    /* a value is known (received, stove answering) */
	uint8_t  dirty;    /* changed since last push to Home Assistant   */
} dp_t;

extern dp_t     g_dp[DP_MAX];          /* sorted by key */
extern uint16_t g_dp_count;
extern volatile uint8_t g_dp_set_changed;   /* set when the stored set changed */

void     stove_init(void);             /* load the remembered set from flash */
uint32_t stove_ident(void);            /* identity the set was discovered on (0 = unknown) */
int      stove_find(uint32_t key);     /* index into g_dp, or -1 */

/* Replace the remembered set with keys[0..n) (sorted, unique) discovered on board
   `ident`. Persists and flags a set change only if set or identity differ. */
void     stove_adopt(const uint32_t *keys, uint16_t n, uint32_t ident);

/* live value of a known datapoint (valid=0: unknown / stove not answering) */
void     stove_set_value(int idx, uint8_t valid, int32_t val);

/* The user chose the set: discoveries on the same board keep it. */
int      stove_user_set(void);
/* text: "+J30070 -B20005 ..." 0 = ok, -1 = syntax or unknown endpoint, -2 = more
   than DP_MAX, -3 = none left */
int      stove_select(const char *text, int n);
/* A DPF_BITS datapoint in the set: is its bit b (0..7) or the whole byte
   (STOVE_BYTE) chosen? In stove_select() "2J30016" adds bit 2, "cJ30016"
   removes it, "+J30016" and "-J30016" mean the byte. */
#define STOVE_BYTE 8
int      stove_bit_on(int b);
void     stove_select_auto(void);      /* back to an automatic set (adopt it next) */
int      stove_parse_key(const char *s, uint32_t *key);   /* "J30070" */

void     stove_forget(void);           /* clear the remembered set */

#endif
