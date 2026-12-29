#include <string.h>
#include "stove_link.h"
#include "stove.h"
#include "samd21_regs.h"
#include "dbg.h"
#include "dpinfo.h"
#include "probe.h"
#include "textlog.h"
#include "scanlog.h"
#include "pagebuf.h"
#include "dpname.h"
#include "portal.h"

/* ---------------- timing (ms) ---------------- */
#define T_BOOT        3000u    /* let the board settle after power-up        */
#define T_FRAME         22u    /* one 20-byte frame at 9600 baud             */
#define T_SCAN_WAIT     70u    /* reply window per id while discovering      */
#define T_POLL_WAIT    300u    /* reply window per datapoint while polling   */
#define T_IDENT_WAIT   300u
#define T_WRITE_WAIT   300u    /* the board echoes a write after ~20 ms       */
#define WRITE_TRIES      3
#define WQ_MAX           8
#define T_ROUND_GAP   2000u    /* pause between poll rounds                  */
#define T_ABSENT_GAP 10000u    /* pause between rounds while nobody answers  */
#define T_RETRY      60000u    /* after a discovery that found nothing       */
#define T_REIDENT   600000u    /* re-check the board identity                */
#define IDENT_TRIES      3
#define MISMATCH_ROUNDS  3
#ifndef STOVE_SIM
#define SCAN_CHUNK     256     /* ids between two poll rounds in a discovery  */
#else
#define SCAN_CHUNK      16
#endif
#define T_STALL_POLL 15000u    /* discovery waiting for the page: poll the set this often */
#define T_PAUSE    120000u     /* no page for so long: pause the discovery, normal work */

/* ---------------- discovery ranges ---------------- */
/* range_t: stove_link.h; keep in ascending key order (B < J, then id) */
#if !defined(STOVE_SIM) || defined(SIM_FULL_RANGES)   /* tests may use the real ranges */
static const range_t k_ranges[] = {
	{ 'A', 20000, 21999 },     /* read/write parameters  -> B */
	{ 'I', 20000, 21999 },     /* read-only values        -> J (e.g. service counter 20118) */
	{ 'I', 30000, 30999 },
	{ 'I', 40000, 40999 },
	{ 'I', 50000, 50999 },
	/* identity letters: 12-character text answers, kept apart (textlog.h) */
	{ 'C', 10000, 10999 }, { 'E', 10000, 10999 }, { 'G', 10000, 10999 },
	{ 'R', 10000, 10999 }, { 'T', 10000, 10999 },
};
#else   /* simulator: same logic, short ranges so a discovery takes seconds */
static const range_t k_ranges[] = {
	{ 'A', 20180, 20184 }, { 'A', 20364, 20364 }, { 'A', 20490, 20499 },
	{ 'A', 20575, 20575 }, { 'I', 20490, 20499 },
	{ 'I', 30000, 30019 }, { 'I', 40000, 40009 }, { 'I', 50000, 50009 },
	{ 'C', 10000, 10002 }, { 'E', 10000, 10002 },
};
#endif
#define NRANGES (sizeof(k_ranges) / sizeof(k_ranges[0]))

/* what a discovery asks, in the letters of the answers as the page shows them
   (B, J; D F H S U = the answers to C E G R T): "B20000-20197 J30000-30255 D10000".
   Every range lies within k_ranges. A list per known device; the one of the
   connected device is used unless the page sends its own. */
#if !defined(STOVE_SIM) || defined(SIM_FULL_RANGES)
static const char k_pre_clima600[] =   /* every J range repeats J30000-J30255; B answers in 20001-20197;
	                                          G<id> comes back as H10102 whatever the ID: only G10102 matches */
	"B20000-20197 J30000-30255 D10000 F10000 H10102";
static const char k_pre_stove[] =      /* the IDs named in the stove table (dpinfo.c), both letters below 30000 */
	"B20005-20006 B20118-20119 B20180-20182 B20199 B20205-20206 B20225 B20230 B20364 B20379 B20493 B20575 B20614 B20801 B21700 "
	"J20005-20006 J20118-20119 J20180-20182 J20199 J20205-20206 J20225 J20230 J20364 J20379 J20493 J20575 J20614 J20801 J21700 "
	"J30001-30012 J30017-30020 J30025-30026 J30033 J30040-30044 J30059 J30084 J30138 J40016 J50006-50010 J50030-50033 J50138 "
	"D10000 F10000 H10000 S10000 U10000";
#else
static const char k_pre_clima600[] = "B20180-20184 J30000-30019 D10000 F10000";
static const char k_pre_stove[] = "B20180-20182 J30001-30012 D10000";
#endif
#define RG_MAX 48
static range_t s_rg[RG_MAX];   /* the discovery running or last run */
static uint8_t s_nrg, s_rg_own;  /* s_rg_own: the page's list waits for the next discovery */

/* ---------------- state ---------------- */
uint8_t  g_link_state = LINK_WAIT;
uint8_t  g_link_present;
uint16_t g_disc_done, g_disc_total, g_disc_hits;
uint8_t  g_disc_truncated;
uint32_t g_link_rx_frames, g_link_tx_frames;
uint16_t g_link_writes_ok, g_link_writes_failed;

static uint32_t s_now, s_next_at, s_reident_at;
static uint8_t  s_force_scan;
static uint32_t s_ident;            /* identity from the current IDENT (0 = none) */
static uint8_t  s_tries;
static char     s_info[BOARD_INFOS][13];   /* identification texts */
static uint8_t  s_info_i;           /* text being asked for, 0 = the identity */
static uint8_t  s_info_alt;         /* bit i: info i came from an answer with another ID (unconfirmed) */
static uint32_t s_info_for;         /* board they belong to */

/* outstanding query */
static uint8_t  s_wait;             /* waiting for a reply */
static char     s_q_letter;
static uint32_t s_q_id;
static uint32_t s_deadline;
/* reply to it (filled by the frame parser) */
static uint8_t  s_got;
static char     s_r_val[12];
static uint8_t  s_praw[18], s_pgot;  /* probe: first frame after the query, whatever it is */
static uint8_t  s_pl;                 /* probe: letter */
static uint32_t s_pid;                /* probe: ID */
static uint32_t s_sniff_end;          /* listen mode: until then */
static void set_baud(uint32_t b);

/* writes (only on request: stove_link_write) */
typedef struct { char l; uint32_t id; uint32_t v; } wr_t;
static wr_t     s_wq[WQ_MAX];
static uint8_t  s_wq_n, s_in_write, s_wr_tries;
static uint8_t  s_def_valid;        /* query deferred while a write goes out */
static char     s_def_q;
static uint32_t s_def_id, s_def_wait;

/* discovery */
static uint8_t  s_rng;
static uint16_t s_id;
static uint8_t  s_brk;               /* poll round within a discovery */
static uint8_t  s_paused;          /* discovery waits for the page, link works normally */
static uint8_t  s_stalled;         /* in LINK_SCAN, nothing asked: buffer full */
static uint32_t s_stall_poll;
/* watching */
/* polling */
static uint16_t s_poll_i, s_answered, s_mismatch;
/* update intervals (dpname_iv): a datapoint is asked when it has no value, has
   no interval, or its interval has passed since its last answer. A round asks
   only those; presence is judged by the ones that had a value. */
static uint32_t s_answer_at[DP_MAX];
static uint16_t s_asked, s_vasked, s_vanswered;
static uint8_t  s_was_valid, s_silent;
static uint8_t  s_was_absent;
static uint32_t s_absent_since;

/* ---------------- frames ---------------- */
static uint8_t  s_rx[18];
static uint8_t  s_rxn;               /* 0xFF = discard until next 0x08 */

static void tx_frame(const char *f18);

static uint32_t fnv1a(const char *p, int n)
{
	uint32_t h = 2166136261u;
	while (n--) { h ^= (uint8_t)*p++; h *= 16777619u; }
	return h ? h : 1;               /* 0 means "no identity" */
}

/* The first digit of an ID is the format of the value: 2 = unsigned, 3 = signed,
   4 = binary digits, 5 = signed 1/100; a '-' stands before the last digits.
   12-char value -> number. Some boards prefix diagnostics with "SYEVO".
   Returns 0 if the field is not numeric. */
int stove_parse_val(const char *v, int32_t *out)
{
	int i = 0, n = 12, neg = 0;
	uint32_t x = 0;
	if (!memcmp(v, "SYEVO", 5)) i = 5;
	if (i >= n) return 0;
	for (; i < n; i++) {
		uint32_t d;
		if (v[i] == '-' && !x && !neg && i < n - 1) { neg = 1; continue; }
		if (v[i] < '0' || v[i] > '9') return 0;
		d = (uint32_t)(v[i] - '0');
		if (x > 214748364u || (x == 214748364u && d > 7u)) x = 0x7FFFFFFFu; else x = x * 10u + d;
	}
	*out = neg ? -(int32_t)x : (int32_t)x;
	return 1;
}

/* The same for one endpoint: settings are 16-bit signed, but read in the
   unsigned format (65531 = -5). Read-only counters may really be that large. */
int stove_decode(uint32_t key, const char *v, int32_t *out)
{
	if (!stove_parse_val(v, out)) return 0;
	if (DP_LETTER(key) == 'B' && DP_ID(key) < 30000u && *out > 32767 && *out < 65536) *out -= 65536;
	return 1;
}

static void on_frame(const uint8_t *f)
{
	uint32_t id = 0;
	int k;
	if (f[0] < 'A' || f[0] > 'Z') return;
	for (k = 1; k < 6; k++) {
		if (f[k] < '0' || f[k] > '9') return;
		id = id * 10u + (uint32_t)(f[k] - '0');
	}
	g_link_rx_frames++;
	if (g_link_state == LINK_PROBE && s_wait && !s_in_write && !s_brk && !s_pgot) {
		memcpy(s_praw, f, 18);
		s_pgot = 1;
	}
	if (s_wait && s_in_write) {
		/* the board echoes a write with the same letter (B) or the query letter (I) */
		int rd = s_q_letter == 'A' || s_q_letter == 'I';   /* or a read asked for by the web page */
		if (id == s_q_id && (rd ? f[0] == s_q_letter + 1 : f[0] == s_q_letter || f[0] == s_q_letter - 1)) {
			memcpy(s_r_val, f + 6, 12);
			s_got = 1;
		}
		return;
	}
	/* The Clima600 answers G10000 with H10102 (first digit kept, then 0102,
	   value 0): take the four digits as the revision, marked unconfirmed. */
	if (s_wait && g_link_state == LINK_IDENT && s_info_i == 2 && s_q_letter == 'G' && f[0] == 'H'
	    && id != s_q_id && id / 10000u == s_q_id / 10000u) {
		memset(s_r_val, 0, sizeof(s_r_val));
		memcpy(s_r_val, f + 2, 4);
		s_info_alt |= 1u << 2;
		s_got = 1;
		return;
	}
	if (s_wait && f[0] == s_q_letter + 1 && id == s_q_id) {
		memcpy(s_r_val, f + 6, 12);
		s_got = 1;
		return;
	}
	/* unsolicited / late answer for a datapoint we know: take the value */
	{
		int d = stove_find(DP_KEY(f[0], id));
		int32_t v;
		if (d >= 0 && stove_decode(DP_KEY(f[0], id), (const char *)f + 6, &v)) stove_set_value(d, 1, v);
	}
}

static void rx_byte(uint8_t c)
{
	if (c == 0x08) { s_rxn = 0; return; }
	if (s_rxn == 0xFF) return;
	if (c == 0x0D) {
		if (s_rxn == 18) on_frame(s_rx);
		s_rxn = 0xFF;
		return;
	}
	if (s_rxn < 18) s_rx[s_rxn++] = c; else s_rxn = 0xFF;
}

/* ---------------- transport ---------------- */
#define RXQ 128
static volatile uint8_t  s_rxq[RXQ];
static volatile uint8_t  s_rxf[RXQ];        /* per byte: UART errors, SN_LOST (listen mode) */
static volatile uint8_t  s_rxh, s_rxt;      /* head written by ISR, tail by tick */
static volatile uint8_t  s_lost;            /* queue was full: SN_LOST on the next byte */

#ifndef STOVE_SIM
static volatile uint8_t  s_txb[20];
static volatile uint8_t  s_txi, s_txn;

void SERCOM4_Handler(void)
{
	uint8_t f = U4_INTFLAG;
	if (f & U_INT_RXC) {
		uint8_t e = (uint8_t)(U4_STATUS & U_STATUS_ERRS);
		uint8_t c = (uint8_t)U4_DATA, h = s_rxh, n = (uint8_t)((h + 1) % RXQ);
		if (e) U4_STATUS = e;
		if (n != s_rxt) { s_rxq[h] = c; s_rxf[h] = (uint8_t)(e | s_lost); s_lost = 0; s_rxh = n; }
		else s_lost = SN_LOST;
	}
	if ((f & U_INT_DRE) && (U4_INTENSET & U_INT_DRE)) {
		if (s_txi < s_txn) U4_DATA = s_txb[s_txi++];
		if (s_txi >= s_txn) U4_INTENCLR = U_INT_DRE;
	}
}

static uint16_t s_baud_reg = 64278u;

static void uart_init(void)
{
	PM_APBCMASK |= PM_APBCMASK_SERCOM4;
	GCLK_CLKCTRL = (uint16_t)(GCLK_ID_SERCOM4_CORE | (0u << 8) | (1u << 14));   /* GCLK0 = 8 MHz */
	while (GCLK_STATUS & GCLK_SYNCBUSY_BIT) { }

	U4_CTRLA = U_CTRLA_SWRST;
	while (U4_SYNCBUSY & 1u) { }
	U4_CTRLA = U_CTRLA_MODE_INT | U_CTRLA_TXPO(1) | U_CTRLA_RXPO(3) | U_CTRLA_DORD;  /* TX PAD2, RX PAD3 */
	U4_BAUD  = s_baud_reg;                     /* 64278 = 65536 * (1 - 16 * 9600 / 8 MHz) */
	U4_CTRLB = U_CTRLB_TXEN | U_CTRLB_RXEN;    /* 8 data bits, 1 stop bit, no parity */
	while (U4_SYNCBUSY & (1u << 2)) { }

	/* PB10 (even) and PB11 (odd) -> peripheral D */
	PB_PMUX(5)    = (uint8_t)(PMUX_FUNC_D | (PMUX_FUNC_D << 4));
	PB_PINCFG(10) = PINCFG_PMUXEN;
	PB_PINCFG(11) = PINCFG_PMUXEN | PINCFG_INEN;

	U4_CTRLA |= U_CTRLA_ENABLE;
	while (U4_SYNCBUSY & 2u) { }
	U4_INTENSET = U_INT_RXC;
	NVIC_ISER = 1u << SERCOM4_IRQn;
}

static void tx_frame(const char *f18)
{
	int i;
	U4_INTENCLR = U_INT_DRE;
	s_txb[0] = 0x08;
	for (i = 0; i < 18; i++) s_txb[1 + i] = (uint8_t)f18[i];
	s_txb[19] = 0x0D;
	s_txi = 0; s_txn = 20;
	g_link_tx_frames++;
	U4_INTENSET = U_INT_DRE;
}
static void sim_tick(void) { }

#else   /* ---------------- STOVE_SIM: a simulated board on the same frame path ---------------- */
#define SIM_MAX 48
static uint32_t s_sim_key[SIM_MAX];
static char     s_sim_val[SIM_MAX][12];
static uint8_t  s_sim_n, s_sim_off, s_sim_all, s_sim_noident = 1, s_sim_clima;
static uint32_t s_sim_writes;      /* B/J frames received (writes) */
static uint32_t s_sim_badq;        /* queries with a non-zero value (must stay 0) */
static uint32_t s_sim_lastw;       /* id of the last write */
static uint16_t s_sim_qn[SIM_MAX]; /* queries per listed datapoint */
static char     s_sim_ident[12];
static uint8_t  s_sim_out[20];
static uint8_t  s_sim_pending;
static uint32_t s_sim_due;

static uint16_t s_baud_reg = 64278u;
static void uart_init(void) { (void)s_lost; }

static void sim_queue_rx(const uint8_t *p, int n)
{
	int i;
	for (i = 0; i < n; i++) {
		uint8_t h = s_rxh, nx = (uint8_t)((h + 1) % RXQ);
		if (nx == s_rxt) return;
		s_rxq[h] = p[i]; s_rxf[h] = 0; s_rxh = nx;
	}
}

static void tx_frame(const char *f)
{
	uint32_t id = 0;
	int k, i;
	g_link_tx_frames++;
	for (k = 1; k < 6; k++) id = id * 10u + (uint32_t)(f[k] - '0');
	if (f[0] == 'B' || f[0] == 'J') {                   /* a write */
		s_sim_writes++; s_sim_lastw = id;
		if (s_sim_off) return;
		memcpy(s_sim_out + 1, f, 18); s_sim_out[0] = 0x08; s_sim_out[19] = 0x0D;
		if (f[0] == 'J') s_sim_out[1] = 'I';            /* command echoed as I */
		else {
			for (i = 0; i < s_sim_n; i++) if (s_sim_key[i] == DP_KEY('B', id)) break;
			if (i == s_sim_n) return;                   /* unknown parameter: silent */
			memcpy(s_sim_val[i], f + 6, 12);            /* parameter changed */
		}
		s_sim_pending = 1;
		s_sim_due = s_now + T_FRAME + 20u;
		return;
	}
	for (k = 6; k < 18; k++) if (f[k] != '0') { s_sim_badq++; break; }
	for (i = 0; i < s_sim_n; i++) if (s_sim_key[i] == DP_KEY(f[0] + 1, id)) s_sim_qn[i]++;
	if (s_sim_off) return;
	s_sim_out[0] = 0x08; s_sim_out[19] = 0x0D;
	memcpy(s_sim_out + 1, f, 18);
	s_sim_out[1] = (uint8_t)(f[0] + 1);
	if (f[0] == 'C') {
		if (s_sim_noident || (id != 10000 && !s_sim_clima)) return;   /* a Clima600 ignores the ID */
		memcpy(s_sim_out + 7, s_sim_ident, 12);
	} else if (f[0] == 'G' && s_sim_clima) {               /* H, first digit, 0102, value 0 */
		memcpy(s_sim_out + 3, "0102000000000000", 16);
	} else if (s_sim_all) {
		memcpy(s_sim_out + 7, "000000000042", 12);
		if (s_sim_all == 2) memcpy(s_sim_out + 14, f + 1, 5);   /* ALLID: the ID as the value, no two alike */
	} else {
		for (i = 0; i < s_sim_n; i++)
			if (s_sim_key[i] == DP_KEY(f[0] + 1, id)) break;
		if (i == s_sim_n) return;                       /* unknown id: board stays silent */
		memcpy(s_sim_out + 7, s_sim_val[i], 12);
	}
	s_sim_pending = 1;
	s_sim_due = s_now + T_FRAME + 2u;                  /* our frame on the wire + reply */
}

static void sim_tick(void)
{
	if (s_sim_pending && (int32_t)(s_now - s_sim_due) >= 0) {
		s_sim_pending = 0;
		sim_queue_rx(s_sim_out, 20);
	}
}

int stove_sim_config(const char *b, int len)
{
	int i = 0, n = 0;
	if (len >= 6 && !memcmp(b, "WRITES", 6)) return (int)s_sim_writes;
	if (len >= 5 && !memcmp(b, "LASTW", 5))  return (int)s_sim_lastw;
	if (len >= 4 && !memcmp(b, "BADQ", 4))   return (int)s_sim_badq;
	if (len >= 2 && !memcmp(b, "QN", 2)) {               /* "QN<n>": queries of listed datapoint n */
		i = len > 2 ? b[2] - '0' : 0; n = i >= 0 && i < s_sim_n ? s_sim_qn[i] : -1;
		if (len > 3 && b[3] == '!') s_sim_qn[i] = 0;
		return n;
	}
	if (len >= 4 && !memcmp(b, "RAW ", 4)) { sim_queue_rx((const uint8_t *)b + 4, len - 4); return 0; }   /* bytes as if the board sent them */
	if (len >= 3 && !memcmp(b, "OFF", 3)) { s_sim_off = 1; return 0; }
	if (len >= 2 && !memcmp(b, "ON", 2))  { s_sim_off = 0; return 0; }
	if (len >= 5 && !memcmp(b, "ALLID", 5)) { s_sim_all = 2; s_sim_off = 0; return 0; }
	if (len >= 3 && !memcmp(b, "ALL", 3)) { s_sim_all = 1; s_sim_off = 0; return 0; }
	if (len >= 8 && !memcmp(b, "CLIMA600", 8)) { s_sim_clima = 1; return 0; }   /* answers C and G like one */
	if (len >= 7 && !memcmp(b, "IDENT -", 7)) { s_sim_noident = 1; return 0; }
	if (len >= 18 && !memcmp(b, "IDENT ", 6)) { memcpy(s_sim_ident, b + 6, 12); s_sim_noident = 0; return 0; }
	s_sim_all = 0;
	while (i < len) {
		if (b[i] != '"') { i++; continue; }
		{
			int s = ++i;
			while (i < len && b[i] != '"') i++;
			if (i - s == 18 && b[s] >= 'A' && b[s] <= 'Z' && n < SIM_MAX) {
				uint32_t id = 0; int k;
				for (k = 1; k < 6; k++) id = id * 10u + (uint32_t)(b[s+k] - '0');
				s_sim_key[n] = DP_KEY(b[s], id);
				memcpy(s_sim_val[n], b + s + 6, 12);
				n++;
			}
			i++;
		}
	}
	s_sim_n = (uint8_t)n;
	memset(s_sim_qn, 0, sizeof(s_sim_qn));
	return n;
}
#endif

/* ---------------- protocol engine ---------------- */
static void start_write(void);

static void do_query(char q, uint32_t id, uint32_t wait)
{
	char f[18];
	int k;
	uint32_t x = id;
	f[0] = q;
	for (k = 5; k >= 1; k--) { f[k] = (char)('0' + x % 10u); x /= 10u; }
	memset(f + 6, '0', 12);
	s_q_letter = q; s_q_id = id;
	s_got = 0; s_pgot = 0; s_wait = 1;
	s_deadline = s_now + T_FRAME + wait;
	tx_frame(f);
}

/* every query goes through here: a pending write is sent first */
static void send_query(char q, uint32_t id, uint32_t wait)
{
	if (s_wq_n && !s_in_write) {
		s_def_valid = 1; s_def_q = q; s_def_id = id; s_def_wait = wait;
		start_write();
		return;
	}
	do_query(q, id, wait);
}

static void tx_write(void)
{
	char f[18];
	int k;
	uint32_t x = s_wq[0].id, v = s_wq[0].v;
	f[0] = s_wq[0].l;
	for (k = 5; k >= 1; k--) { f[k] = (char)('0' + x % 10u); x /= 10u; }
	for (k = 17; k >= 6; k--) { f[k] = (char)('0' + v % 10u); v /= 10u; }
	s_q_letter = s_wq[0].l; s_q_id = s_wq[0].id;
	s_got = 0; s_wait = 1;
	s_deadline = s_now + T_FRAME + T_WRITE_WAIT;
	tx_frame(f);
}

static void start_write(void)
{
	s_in_write = 1; s_wr_tries = 0;
	tx_write();
}

/* ---- one value for the web page ---- */
static uint32_t s_op_key;
static int32_t  s_op_v, s_op_want;
static uint8_t  s_op_put, s_op_st = 4;
static uint8_t  s_op_pre;          /* s_wq[0] is the read before a write: no answer, no write */

static void op_done(wr_t w)
{
	uint32_t key = DP_KEY(w.l + 1, w.id);
	int d = stove_find(key);
	if (!s_got || !stove_decode(key, s_r_val, &s_op_v)) { s_op_st = 3; return; }
	if (d >= 0) stove_set_value(d, 1, s_op_v);
	s_op_st = s_op_put && s_op_v != s_op_want ? 2 : 1;
}

static void op_queue(char l, uint32_t id, uint32_t v)
{
	s_wq[s_wq_n].l = l; s_wq[s_wq_n].id = id; s_wq[s_wq_n].v = v;
	s_wq_n++;
}

int dp_range(uint32_t key, int32_t *lo, int32_t *hi)
{
	const dpinfo_t *i = dpinfo_find(key);
	*lo = -32768; *hi = 32767;                     /* what stove_decode() can show */
	if (dpname_lim(key, lo, hi)) return 1;         /* the user's limits */
	if (!i || (i->flags & DPF_BITS)) return 0;
	if (i->kind == DPK_SELECT && i->nopts) { *lo = i->opts[0].code; *hi = i->opts[i->nopts - 1].code; return 1; }
	if (!i->min && !i->max) return 0;
	*lo = i->min; *hi = i->max;
	return 1;
}

static int op_start(uint32_t key, int put, int32_t v)
{
	if (!s_op_st || s_wq_n + 3 > WQ_MAX) return -1;
	if (g_link_state == LINK_SCAN || !stove_link_known_board() || !stove_link_in_ranges(key)) return -2;
	if (put) {
		int32_t lo, hi;
		if (DP_LETTER(key) != 'B') return -3;
		dp_range(key, &lo, &hi);
		if (v < lo || v > hi) return -4;
		/* the module keeps no list of what the discovery found: an ID outside
		   the set is written only if it answers a read first */
		if (stove_find(key) < 0) { op_queue('A', DP_ID(key), 0); s_op_pre = 1; }
		op_queue('B', DP_ID(key), v < 0 ? (uint32_t)(v + 65536) : (uint32_t)v);   /* as the board shows it */
	}
	op_queue((char)(DP_LETTER(key) - 1), DP_ID(key), 0);
	s_op_key = key; s_op_put = (uint8_t)put; s_op_want = v; s_op_st = 0;
	return 0;
}
int stove_link_get(uint32_t key) { return op_start(key, 0, 0); }
int stove_link_put(uint32_t key, int32_t v) { return op_start(key, 1, v); }
int stove_link_result(uint32_t *key, int32_t *v) { *key = s_op_key; *v = s_op_v; return s_op_st; }

static void write_done(void)
{
	wr_t w = s_wq[0];
	uint8_t i;
	if (!s_got && ++s_wr_tries < WRITE_TRIES) { tx_write(); return; }
	if (w.l == 'A' || w.l == 'I') {
		if (s_op_pre) {                            /* the read before a write */
			s_op_pre = 0;
			if (!s_got) {                          /* no such setting: drop its write and read back */
				for (i = 1; i < s_wq_n && i < 3; ) {
					if (s_wq[i].id == w.id && (s_wq[i].l == 'B' || s_wq[i].l == 'A')) {
						uint8_t k; for (k = i + 1; k < s_wq_n; k++) s_wq[k-1] = s_wq[k];
						s_wq_n--;
					} else i++;
				}
				s_op_st = 3;
			}
			goto next;
		}
		op_done(w);
		goto next;
	}
	if (w.l == 'B') {                              /* show the confirmed (or old) value */
		int d = stove_find(DP_KEY('B', w.id));
		int32_t v;
		if (s_got && d >= 0 && stove_decode(DP_KEY('B', w.id), s_r_val, &v)) stove_set_value(d, 1, v);
		else if (d >= 0) g_dp[d].dirty = 1;        /* HA control snaps back */
	}
	if (s_got) { g_link_writes_ok++; mb_log("stove: write confirmed"); }
	else       { g_link_writes_failed++; mb_log("stove: write not confirmed"); }
next:
	for (i = 1; i < s_wq_n; i++) s_wq[i-1] = s_wq[i];
	s_wq_n--;
	if (s_wq_n) { s_wr_tries = 0; tx_write(); return; }
	s_in_write = 0;
	if (s_def_valid) { s_def_valid = 0; do_query(s_def_q, s_def_id, s_def_wait); }
}

int stove_link_write(char letter, uint32_t id, uint32_t value)
{
	uint8_t i;
	if (stove_link_readonly()) return -1;
	if (letter == 'B') {
		if (stove_find(DP_KEY('B', id)) < 0) return -1;      /* only discovered parameters */
		if (value > 999999999u) return -1;
	} else if (letter == 'J') {
		if (!(id == STOVE_CMD_ON || id == STOVE_CMD_OFF || id == STOVE_CMD_UNBLOCK) || value != 1u) return -1;
	} else return -1;
	for (i = 0; i < s_wq_n; i++)
		if (s_wq[i].l == letter && s_wq[i].id == id && !(s_in_write && i == 0)) { s_wq[i].v = value; return 0; }
	if (s_wq_n >= WQ_MAX) return -1;
	s_wq[s_wq_n].l = letter; s_wq[s_wq_n].id = id; s_wq[s_wq_n].v = value;
	s_wq_n++;
	return 0;
}

static void go_wait(uint32_t ms) { g_link_state = LINK_WAIT; s_next_at = s_now + ms; }

static void go_ident(void)
{
	g_link_state = LINK_IDENT;
	s_tries = 0; s_ident = 0; s_info_i = 0;
	send_query('C', 10000, T_IDENT_WAIT);
}

/* "B20000-20197 J30000 ..." -> ranges sorted by key (B < D < ... < J < S < U, then id),
   overlaps joined. o 0: only checks (nothing written). >0 count, -1 unreadable,
   -2 outside k_ranges, -3 more than RG_MAX */
int stove_link_ranges_parse(const char *t, int n, range_t *o)
{
	int k = 0, i, j, c = 0;
	range_t r;
	while (k < n) {
		uint32_t a = 0, b;
		char L = t[k];
		if (L == ' ' || L == ',' || L == ';') { k++; continue; }
		if (L >= 'a' && L <= 'z') L = (char)(L - 32);
		if (!L || !strchr("BDFHJSU", L)) return -1;
		for (k++, i = 0; k < n && t[k] >= '0' && t[k] <= '9' && i < 6; k++, i++) a = a * 10u + (uint32_t)(t[k] - '0');
		if (!i) return -1;
		b = a;
		if (k < n && (t[k] == '-' || t[k] == '.')) {
			while (k < n && (t[k] == '-' || t[k] == '.')) k++;
			if (k < n && (t[k] == L || t[k] == L + 32)) k++;          /* "B20000-B20197" */
			for (b = 0, i = 0; k < n && t[k] >= '0' && t[k] <= '9' && i < 6; k++, i++) b = b * 10u + (uint32_t)(t[k] - '0');
			if (!i) return -1;
		}
		if ((k < n && !strchr(" ,;", t[k])) || b < a) return -1;
		r.q = (char)(L - 1); r.from = (uint16_t)a; r.to = (uint16_t)b;
		for (i = 0; i < (int)NRANGES; i++)
			if (k_ranges[i].q == r.q && a >= k_ranges[i].from && b <= k_ranges[i].to) break;
		if (i == (int)NRANGES) return -2;
		if (!o) { if (++c > RG_MAX) return -3; continue; }
		/* sorted insert, then join neighbours of the same letter */
		for (i = 0; i < c && (o[i].q < r.q || (o[i].q == r.q && o[i].from <= r.from)); i++) ;
		if (i > 0 && o[i-1].q == r.q && o[i-1].to + 1u >= r.from) { if (r.to > o[i-1].to) o[i-1].to = r.to; i--; }
		else {
			if (c >= RG_MAX) return -3;
			for (j = c; j > i; j--) o[j] = o[j-1];
			o[i] = r; c++;
		}
		while (i + 1 < c && o[i+1].q == o[i].q && o[i].to + 1u >= o[i+1].from) {
			if (o[i+1].to > o[i].to) o[i].to = o[i+1].to;
			for (j = i + 1; j + 1 < c; j++) o[j] = o[j+1];
			c--;
		}
	}
	return c ? c : -1;
}

static int num_text(char *b, uint32_t v) { char t[6]; int n = 0, k = 0; do t[n++] = (char)('0' + v % 10u); while ((v /= 10u) && n < 6); while (n) b[k++] = t[--n]; return k; }
/* a list as text, in the page's letters */
int stove_link_ranges_text(char *b, int max, const range_t *r, int nr)
{
	int n = 0, i;
	for (i = 0; i < nr && n < max - 14; i++) {
		if (i) b[n++] = ' ';
		b[n++] = (char)(r[i].q + 1);
		n += num_text(b + n, r[i].from);
		if (r[i].to != r[i].from) { b[n++] = '-'; n += num_text(b + n, r[i].to); }
	}
	return n;
}

/* 0 Clima600, 1 stoves, 2 everything (0: build it from stove_link_all_ranges) */
const char *stove_link_preset(int which) { return which == 0 ? k_pre_clima600 : which == 1 ? k_pre_stove : 0; }
int stove_link_preset_default(void) { return stove_link_board() == BOARD_CLIMA600 ? 0 : 2; }
const range_t *stove_link_all_ranges(int *n) { *n = (int)NRANGES; return k_ranges; }
const range_t *stove_link_disc_ranges(int *n) { *n = s_nrg; return s_rg; }

/* the page's own list for the next discovery, then rediscover: the number of
   IDs, or <0 as _parse (then nothing changes) */
int stove_link_rescan_ranges(const char *t, int n)
{
	int k = stove_link_ranges_parse(t, n, 0), i, ids = 0;
	if (k < 0) return k;
	k = stove_link_ranges_parse(t, n, s_rg);
	s_nrg = (uint8_t)k; s_rg_own = 1;
	for (i = 0; i < k; i++) ids += s_rg[i].to - s_rg[i].from + 1;
	stove_link_rescan();
	return ids;
}

static void load_ranges(void)
{
	int k, i;
	const char *p;
	if (s_rg_own) { s_rg_own = 0; return; }
	p = stove_link_preset(stove_link_preset_default());
	if (p && (k = stove_link_ranges_parse(p, (int)strlen(p), s_rg)) > 0) { s_nrg = (uint8_t)k; return; }
	for (i = 0; i < (int)NRANGES; i++) s_rg[i] = k_ranges[i];
	s_nrg = (uint8_t)NRANGES;
}

static void go_scan(void)
{
	uint16_t i;
	g_link_state = LINK_SCAN;
	load_ranges();
	g_disc_total = 0;
	for (i = 0; i < s_nrg; i++) g_disc_total += (uint16_t)(s_rg[i].to - s_rg[i].from + 1);
	g_disc_done = 0; g_disc_hits = 0; g_disc_truncated = 0;
	s_rng = 0; s_id = s_rg[0].from;
	s_force_scan = 0; s_brk = 0; s_paused = 0; s_stalled = 0;
	scanlog_begin();
	textlog_begin();
	if (!stove_link_known_board()) stove_select_auto();   /* another board: the page chooses again */
	mb_log("stove: discovering datapoints");
	send_query(s_rg[0].q, s_id, T_SCAN_WAIT);
}

static int due(int i)
{
	uint32_t iv;
	if (!g_dp[i].valid) return 1;
	iv = dpname_iv(g_dp[i].key);
	return !iv || (int32_t)(s_now - s_answer_at[i]) >= (int32_t)(iv * 1000u);
}
static uint16_t next_due(uint16_t i) { while (i < g_dp_count && !due(i)) i++; return i; }

static void poll_query(void);
static void poll_round_end(void);
static void go_poll(void)
{
	g_link_state = LINK_POLL;
	s_answered = 0; s_asked = 0; s_vasked = 0; s_vanswered = 0;
	if (!g_dp_count) { go_wait(T_RETRY); return; }
	s_poll_i = next_due(0);
	if (s_poll_i < g_dp_count) poll_query();
	else poll_round_end();                         /* nothing due */
}


static void after_ident(void)
{
	s_reident_at = s_now + T_REIDENT;
	s_mismatch = 0;
	s_was_absent = 0;
	if (!s_force_scan && s_paused) { if (g_dp_count) go_poll(); else go_wait(T_ROUND_GAP); }   /* waits for the page */
	else if (!s_force_scan && g_dp_count && (s_ident == 0 || s_ident == stove_ident())) go_poll();
	else go_scan();
}
/* every answer goes to the page (scanlog.h); the choice for Home Assistant is
   made there and comes back by stove_select() */
int stove_link_in_ranges(uint32_t key)
{
	uint32_t i, id = DP_ID(key);
	char q = (char)(DP_LETTER(key) - 1);
	if (q != 'A' && q != 'I') return 0;
	for (i = 0; i < NRANGES; i++)
		if (k_ranges[i].q == q && id >= k_ranges[i].from && id <= k_ranges[i].to) return 1;
	return 0;
}

int stove_link_known_board(void) { return s_ident == 0 || s_ident == stove_ident(); }

/* the value just received belongs to whatever was asked for: the set may have
   been edited meanwhile */
static void take_answer(void)
{
	uint32_t key = DP_KEY(s_q_letter + 1, s_q_id);
	int32_t v;
	int i;
	if (!s_got || !stove_decode(key, s_r_val, &v)) return;
	i = stove_find(key);
	stove_set_value(i, 1, v);
	if (i >= 0) s_answer_at[i] = s_now;
}

static void poll_query(void)
{
	s_asked++;
	s_was_valid = g_dp[s_poll_i].valid;
	if (s_was_valid) s_vasked++;
	send_query((char)(DP_LETTER(g_dp[s_poll_i].key) - 1), DP_ID(g_dp[s_poll_i].key), T_POLL_WAIT);
}

/* the next id of the discovery, or wait: buffer full (the page has not taken
   the answers yet). Waiting, the set is polled every T_STALL_POLL; with no page
   for T_PAUSE the discovery pauses and the link works as without it. */
static void scan_next(void)
{
	if (scanlog_room()) { s_stalled = 0; send_query(s_rg[s_rng].q, s_id, T_SCAN_WAIT); return; }
	if ((int32_t)(s_now - scanlog_asked_at()) >= (int32_t)T_PAUSE && (int32_t)(s_now - s_stall_poll) >= 0) {
		s_paused = 1; s_stalled = 0;
		mb_log("stove: discovery paused, waiting for the page");
		if (g_dp_count && stove_link_known_board()) go_poll(); else go_wait(T_ROUND_GAP);
		return;
	}
	if (g_dp_count && stove_link_known_board() && (int32_t)(s_now - s_stall_poll) >= 0) {
		s_stall_poll = s_now + T_STALL_POLL;
		s_poll_i = next_due(0);
		if (s_poll_i < g_dp_count) { s_stalled = 0; s_brk = 1; poll_query(); return; }
	}
	s_stalled = 1; s_got = 0; s_wait = 1; s_deadline = s_now + 200u;   /* look again */
}

/* the page took answers: a paused discovery goes on (from LINK_WAIT) */
int stove_link_scan_paused(void) { return s_paused; }

static void scan_step(void)
{
	if (s_stalled) { scan_next(); return; }
	if (s_brk) {
		take_answer();
		if ((s_poll_i = next_due((uint16_t)(s_poll_i + 1))) < g_dp_count) { poll_query(); return; }
		s_brk = 0;
		scan_next();
		return;
	}
	take_answer();
	if (s_got) {
		if (textlog_letter(s_q_letter)) textlog_add(DP_KEY(s_q_letter + 1, s_q_id), s_r_val);
		else scanlog_add(DP_KEY(s_q_letter + 1, s_q_id), s_r_val);   /* ascending: ranges are sorted */
		g_disc_hits++;
	}
	g_disc_done++;
	if (++s_id > s_rg[s_rng].to) {
		if (++s_rng >= s_nrg) {
			g_link_present = g_disc_hits > 0;
			if (!g_disc_hits) {                    /* nobody answered: keep what we have */
				mb_log("stove: no answer, keeping stored set");
				go_wait(T_RETRY);
				return;
			}
			textlog_end();
			scanlog_end();
			s_was_absent = 0;
			if (g_dp_count) go_poll(); else go_wait(T_ROUND_GAP);
			return;
		}
		s_id = s_rg[s_rng].from;
	}
	if (g_disc_done % SCAN_CHUNK == 0 && g_disc_hits && g_dp_count && stove_link_known_board() &&
	    (s_poll_i = next_due(0)) < g_dp_count) {
		s_brk = 1;
		poll_query();
		return;
	}
	scan_next();
}


static void poll_round_end(void)
{
	uint16_t i, n, a;
	/* a full round counts all, else only those that had a value: one without
	   any may never answer */
	n = s_asked == g_dp_count ? s_asked : s_vasked;
	a = s_asked == g_dp_count ? s_answered : s_vanswered;
	if (!n) { n = s_asked; a = s_answered; }
	if (!n) {                                      /* nothing was due */
		if ((int32_t)(s_now - s_reident_at) >= 0) { go_ident(); return; }
		go_wait(T_ROUND_GAP);
		return;
	}
	if (a == 0 && n < 3 && ++s_silent < 2) {       /* one or two missed answers: ask again */
		go_wait(T_ROUND_GAP);
		return;
	}
	if (a) s_silent = 0;
	if (a == 0) {                                  /* stove unplugged -- or another board */
		s_silent = 0;
		if (!s_was_absent) {
			for (i = 0; i < g_dp_count; i++) stove_set_value(i, 0, 0);
			s_absent_since = s_now;
		}
		g_link_present = 0; s_was_absent = 1;
		/* a board without identity answer cannot be told apart from a silent
		   one: after a while look once what answers (adopts only if anything does) */
		if (s_ident == 0 && (int32_t)(s_now - s_absent_since) >= (int32_t)T_REIDENT) {
			s_absent_since = s_now;
			s_force_scan = 1;
		}
		go_wait(T_ABSENT_GAP);                     /* -> identity check, then poll or discover */
		return;
	}
	g_link_present = 1;
	if (s_was_absent) {                            /* back: maybe another board */
		s_was_absent = 0;
		go_ident();
		return;
	}
	if ((uint32_t)a * 2u < n) {
		if (++s_mismatch >= MISMATCH_ROUNDS) {
			mb_log("stove: stored set no longer answers, rediscovering");
			s_force_scan = 1;
			go_ident();
			return;
		}
	} else s_mismatch = 0;
	if ((int32_t)(s_now - s_reident_at) >= 0) { go_ident(); return; }
	go_wait(T_ROUND_GAP);
}

static void poll_step(void)
{
	if (s_got) {
		s_answered++;
		if (s_was_valid) s_vanswered++;
		take_answer();
	}
	if ((s_poll_i = next_due((uint16_t)(s_poll_i + 1))) >= g_dp_count) { poll_round_end(); return; }
	poll_query();
}

uint32_t stove_link_board(void) { return s_ident ? s_ident : stove_ident(); }
int stove_link_readonly(void) { return s_ident == BOARD_CLIMA600 || stove_ident() == BOARD_CLIMA600; }
const char *stove_link_info(int i) { return s_info[i]; }
int stove_link_info_unconfirmed(int i) { return s_info_alt >> i & 1; }

static void info_query(void)
{
	static const char q[BOARD_INFOS + 1] = "CEGRT";
	send_query(q[s_info_i], s_info_i == 1 ? 10001 : 10000, T_IDENT_WAIT);
}

static void ident_step(void)
{
	if (s_info_i) {                                /* version etc.: optional */
		if (s_got) memcpy(s_info[s_info_i], s_r_val, 12);
		else if (++s_tries < IDENT_TRIES) { info_query(); return; }
		s_tries = 0;
		if (++s_info_i < BOARD_INFOS) { info_query(); return; }
		s_info_i = 0;
		s_info_for = s_ident;
		after_ident();
		return;
	}
	if (s_got) {
		s_ident = fnv1a(s_r_val, 12);
		if (s_ident == s_info_for) { after_ident(); return; }
		memset(s_info, 0, sizeof(s_info));
		s_info_alt = 0;
		memcpy(s_info[0], s_r_val, 12);
		s_tries = 0; s_info_i = 1;
		info_query();
		return;
	}
	if (++s_tries < IDENT_TRIES) { send_query('C', 10000, T_IDENT_WAIT); return; }
	s_ident = 0;                                   /* board has no identity answer */
	after_ident();
}

void stove_link_init(void)
{
	s_rxn = 0xFF;
	uart_init();
	go_wait(T_BOOT);
}

/* ---------------- probe (/probe) ---------------- */
static void probe_send(void)
{
	send_query(g_probe_letters[s_pl], s_pid, T_SCAN_WAIT);
}

/* the next ID, or wait: the page buffer is full. Waiting, the set is polled
   every T_STALL_POLL; with no page for T_PAUSE the probe stops. */
static void probe_next(void)
{
	if (probe_room()) { s_stalled = 0; probe_send(); return; }
	if ((int32_t)(s_now - pagebuf_asked_at()) >= (int32_t)T_PAUSE) {
		s_stalled = 0;
		g_probe_on = 0;
		mb_log("probe: stopped, no page");
		go_poll();
		return;
	}
	if (g_dp_count && (int32_t)(s_now - s_stall_poll) >= 0) {
		s_stall_poll = s_now + T_STALL_POLL;
		s_poll_i = next_due(0);
		if (s_poll_i < g_dp_count) { s_stalled = 0; s_brk = 1; poll_query(); return; }
	}
	s_stalled = 1; s_got = 0; s_pgot = 0; s_wait = 1; s_deadline = s_now + 200u;   /* look again */
}

static void probe_step(void)
{
	if (s_stalled) {
		if (!g_probe_on) { s_stalled = 0; go_poll(); return; }   /* stopped (Rediscover) */
		probe_next();
		return;
	}
	if (s_brk) {                                   /* a poll round in between, as in a discovery */
		take_answer();
		if ((s_poll_i = next_due((uint16_t)(s_poll_i + 1))) < g_dp_count) { poll_query(); return; }
		s_brk = 0;
		if (!g_probe_on) { go_poll(); return; }
		probe_next();
		return;
	}
	if (s_pgot) probe_add(s_q_letter, s_q_id, s_praw);
	g_probe_done++;
	if (g_probe_to != PROBE_PATTERN) s_pid++;                      /* a range: every ID */
	else s_pid += s_pid % 1000u < PROBE_PER - 1u ? 1u : 1001u - PROBE_PER;   /* PP000-PP009 */
	if (s_pid > (g_probe_to != PROBE_PATTERN ? g_probe_to : (PROBE_BLOCKS - 1u) * 1000u + PROBE_PER - 1u)) {
		s_pid = g_probe_to != PROBE_PATTERN ? g_probe_from : 0;
		if (!g_probe_letters[++s_pl] || !g_probe_on) {
			probe_end();
			mb_log("probe: done");
			go_poll();
			return;
		}
	}
	if (!g_probe_on) { go_poll(); return; }       /* stopped (Rediscover, no page) */
	if (g_probe_done % SCAN_CHUNK == 0 && (s_poll_i = next_due(0)) < g_dp_count) {
		s_brk = 1;
		poll_query();
		return;
	}
	probe_next();
}

/* ---------------- listen mode (/sniff) ---------------- */
static void set_baud(uint32_t b)
{
	s_baud_reg = (uint16_t)(65536u - (b * 16384u + 62500u) / 125000u);   /* 65536 * 16 * b / 8 MHz, b <= 250000 */
#ifndef STOVE_SIM
	NVIC_ICER = 1u << SERCOM4_IRQn;              /* no interrupt while the UART is reset */
#endif
	uart_init();
}

int stove_link_sniff(uint32_t baud, uint32_t seconds)
{
	if (baud < 1200u || baud > 250000u || !seconds || seconds > 3600u) return -1;
	if (g_link_state == LINK_SCAN || g_link_state == LINK_PROBE || g_link_state == LINK_SNIFF || s_in_write || s_paused) return 0;
	sniff_begin(baud, s_now);
	s_wait = 0; s_brk = 0;
	g_link_state = LINK_SNIFF;
	s_sniff_end = s_now + seconds * 1000u;
	set_baud(baud);
	mb_log("listen: started");
	return 1;
}

void stove_link_sniff_stop(void)
{
	if (g_link_state == LINK_SNIFF) s_sniff_end = s_now;
}

uint32_t stove_link_sniff_left(void)        /* seconds */
{
	return g_link_state == LINK_SNIFF ? (s_sniff_end - s_now) / 1000u : 0u;
}

int stove_link_probe(const char *l, int n, uint32_t from, uint32_t to)
{
	int r;
	if (g_link_state == LINK_SCAN || g_link_state == LINK_PROBE || g_link_state == LINK_SNIFF || s_in_write || s_paused) return 0;
	if ((r = probe_begin(l, n, from, to, s_now)) <= 0) return r;
	s_wait = 0; s_stalled = 0;
	s_pl = 0; s_pid = to != PROBE_PATTERN ? from : 0; s_brk = 0;
	g_link_state = LINK_PROBE;
	mb_log("probe: started");
	probe_send();
	return 1;
}

void stove_link_rescan(void)
{
	s_force_scan = 1;
	if (g_link_state == LINK_PROBE) { g_probe_on = 0; return; }       /* probe_step ends it, then the discovery */
	if (g_link_state == LINK_SNIFF) { s_sniff_end = s_now; return; }  /* the tick ends it */
	if (!s_in_write) { s_wait = 0; go_ident(); }                       /* also a running discovery starts again */
}

void stove_link_tick(uint32_t ms)
{
	s_now = ms;
	sim_tick();
	while (s_rxt != s_rxh) {
		uint8_t c = s_rxq[s_rxt], f = s_rxf[s_rxt];
		s_rxt = (uint8_t)((s_rxt + 1) % RXQ);
		if (g_link_state == LINK_SNIFF) sniff_add(c, f, ms);
		else rx_byte(c);
	}
	if (g_link_state == LINK_SNIFF) {             /* listen only: nothing is sent */
		sniff_tick(ms);
		if ((int32_t)(s_now - s_sniff_end) >= 0 || !g_sniff_on) {
			sniff_end();
			set_baud(9600u);
			mb_log("listen: done");
			s_rxn = 0xFF; s_wait = 0;
			go_ident();                           /* the controller may have restarted */
		}
		return;
	}
	if (g_link_state == LINK_WAIT && !s_wait) {
		if (s_wq_n) { s_def_valid = 0; start_write(); return; }   /* idle: write now */
		if ((int32_t)(s_now - s_next_at) < 0) return;
		if (s_paused && !s_force_scan && scanlog_room() && (int32_t)(s_now - scanlog_asked_at()) < (int32_t)T_PAUSE) {
			s_paused = 0; g_link_state = LINK_SCAN;      /* the page is back: go on */
			mb_log("stove: discovery goes on");
			scan_next();
			return;
		}
		if (g_dp_count && !s_force_scan && g_link_present &&
		    (int32_t)(s_now - s_reident_at) < 0) go_poll();
		else go_ident();                           /* boot, absent, rediscovery, periodic */
		return;
	}
	if (!s_wait) return;
	if (!s_got && !(s_pgot && g_link_state == LINK_PROBE && !s_brk) && (int32_t)(s_now - s_deadline) < 0) return;
	s_wait = 0;
	if (s_in_write) { write_done(); return; }
	switch (g_link_state) {
	case LINK_IDENT: ident_step(); break;
	case LINK_SCAN:  scan_step();  break;
	case LINK_POLL:  poll_step();  break;
	case LINK_PROBE: probe_step(); break;
	}
}
