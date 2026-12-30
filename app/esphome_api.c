/* ESPHome native API server (plaintext) — see esphome_api.h.
   Protocol (ESPHome 2026.x): frame = 0x00, varint payload_len, varint msg_type,
   payload. No handshake/auth for plaintext; we still answer a legacy
   Authentication/Connect (id 3) with id 4 for older Home Assistant builds.

   Connections are accepted only once the stove's datapoints are known (a set
   remembered in flash counts), so Home Assistant never links a partial device.

   Entities: Power on / Power off / Unblock buttons, an LED brightness slider, a
   "Stove" thermostat (when the stove has state + setpoint datapoints), and one
   entity per stove datapoint learned at runtime (stove.c). Known IDs (dpinfo.c)
   get a name, unit and type: sensor, text sensor (state/error texts), select
   (power level) or number (setpoints). Unknown IDs keep their raw name and are
   disabled by default; unknown read/write (B) datapoints also get a raw number
   control, disabled by default. When the learned set changes, all API clients
   are dropped so Home Assistant re-reads the entity list. */
#include <string.h>
#include "socket/include/socket.h"
#include "driver/include/m2m_types.h"
#include "driver/include/m2m_wifi.h"
#include "pb.h"
#include "dbg.h"
#include "stove.h"
#include "portal.h"
#include "srvcheck.h"
#include "esphome_api.h"
#include "winc_socket.h"
#include "stove_link.h"
#include "led.h"
#include "dpinfo.h"
#include "noise.h"
#include "apikey.h"
#include "dpname.h"

/* ---- message type IDs ---- */
#define MT_HELLO_REQ      1
#define MT_HELLO_RESP     2
#define MT_AUTH_REQ       3   /* legacy, deprecated */
#define MT_AUTH_RESP      4
#define MT_DISCONNECT_REQ 5
#define MT_DISCONNECT_RESP 6
#define MT_PING_REQ       7
#define MT_PING_RESP      8
#define MT_DEVINFO_REQ    9
#define MT_DEVINFO_RESP   10
#define MT_LIST_REQ       11
#define MT_LIST_BINARY    12
#define MT_LIST_SENSOR    16
#define MT_LIST_SWITCH    17
#define MT_LIST_TEXT      18
#define MT_LIST_DONE      19
#define MT_SUBSCRIBE      20
#define MT_STATE_BINARY   21
#define MT_STATE_SENSOR   25
#define MT_STATE_SWITCH   26
#define MT_STATE_TEXT     27
#define MT_SWITCH_CMD     33
#define MT_LIST_CLIMATE   46
#define MT_STATE_CLIMATE  47
#define MT_CLIMATE_CMD    48
#define MT_LIST_NUMBER    49
#define MT_STATE_NUMBER   50
#define MT_NUMBER_CMD     51
#define MT_LIST_SELECT    52
#define MT_STATE_SELECT   53
#define MT_SELECT_CMD     54
#define MT_LIST_BUTTON    61
#define MT_BUTTON_CMD     62

#define API_VER_MAJOR 1
#define API_VER_MINOR 10

/* firmware version, shown on Home Assistant's device page (DeviceInfo) */
#define FW_VERSION     "1.19.0"

#define KEY_BTN_ON     9u      /* datapoint keys have a letter in bits 24..31 */
#define KEY_BTN_OFF    10u
#define KEY_BTN_UNBLOCK 11u
#define KEY_LED_BRIGHTNESS 12u
#define KEY_CLIMATE    13u
#define KEY_WEB        14u
#define KEY_BIT(key, b) DP_BITKEY(key, b)   /* bit b of a datapoint (stove.h) */
#define KEY_NUMBER_BIT 0x80000000u   /* control (number/select) = datapoint key | bit 31 */
#define SC_MEASUREMENT 1
#define EC_CONFIG      1
#define EC_DIAGNOSTIC  2
#define NUMBER_MODE_BOX 1
#define NUMBER_MODE_SLIDER 2
#define CLIMATE_OFF    0
#define CLIMATE_HEAT   3
#define ACTION_OFF     0
#define ACTION_HEATING 3
#define ACTION_IDLE    4
#define ACTION_FAN     6
#define NBTN           3
#define NUMBER_MAX     999999                    /* raw-control ceiling: int form... */

/* entity index: 0..2 buttons, 3 LED brightness, 4 thermostat (only listed when
   the stove has state + setpoint), 5 web interface switch, then one entity per datapoint (sensor, text
   sensor, select or number, by dpinfo.c), then a raw number control for every
   B datapoint the table does not turn into a control, then the 8 bits of
   every bitwise datapoint (stove_bitwise()). */
#define IDX_LED     NBTN
#define IDX_CLIMATE (NBTN + 1)
#define IDX_WEB     (NBTN + 2)
#define IDX_DP0     (NBTN + 3)
static uint8_t gLedPush, gClimPush, gWebPush;   /* push these states on the next tick */
void esphome_web_changed(void){ gWebPush = 1; }   /* switched on the web page: tell HA */

static const dpinfo_t *dp_info(int j){ return dpinfo_find(g_dp[j].key); }
/* B datapoint the table knows as a select or number */
static int is_control(int j){
	const dpinfo_t *i = dp_info(j);
	return DP_LETTER(g_dp[j].key) == 'B' && i && (i->kind == DPK_SELECT || i->kind == DPK_NUMBER);
}
/* the datapoint's own entity: DPK_SENSOR, DPK_TEXT, DPK_SELECT or DPK_NUMBER */
static int prim_kind(int j){
	const dpinfo_t *i = dp_info(j);
	if (is_control(j)) return i->kind;
	if (i && (i->kind == DPK_TEXT || i->kind == DPK_SELECT)) return DPK_TEXT;
	return DPK_SENSOR;
}
static int has_raw_number(int j){ return DP_LETTER(g_dp[j].key) == 'B' && !is_control(j) && !stove_link_readonly(); }
static int n_raw(void){ int j, n = 0; for (j=0;j<(int)g_dp_count;j++) if (has_raw_number(j)) n++; return n; }
static int is_bits(int j){ return stove_bitwise(g_dp[j].key); }
static int n_bits(void){ int j, n = 0; for (j=0;j<(int)g_dp_count;j++) if (is_bits(j)) n++; return n; }
static int nth_bits(int k){ int j; for (j=0;j<(int)g_dp_count;j++) if (is_bits(j) && k-- == 0) return j; return -1; }
static int idx_bits(void) { return IDX_DP0 + (int)g_dp_count + n_raw(); }
static int nent(void) { return idx_bits() + 8 * n_bits(); }
static int nth_raw(int k){ int j; for (j=0;j<(int)g_dp_count;j++) if (has_raw_number(j) && k-- == 0) return j; return -1; }

/* ---- float32 without soft-float ----------------------------------------
   No float arithmetic in the image (libgcc's soft-float is ~3.7 KB): values go
   out as IEEE-754 bits built from integers, commands come in as bits and are
   rounded to an integer once. */
/* int32 -> float32 bits, round-to-nearest-even (same bits as a (float) cast) */
static uint32_t i2f_bits(int32_t x){
	uint32_t mag = x < 0 ? 0u - (uint32_t)x : (uint32_t)x, sg = x < 0 ? 0x80000000u : 0;
	int s = 0;
	if (!mag) return 0;
	while ((mag >> s) >= (1u << 24)) s++;
	if (s) {
		uint32_t m = mag >> s, rem = mag & ((1u << s) - 1), half = 1u << (s - 1);
		if (rem > half || (rem == half && (m & 1))) m++;
		if (m >> 24) { m >>= 1; s++; }
		mag = m;
	} else while (!(mag >> 23)) { mag <<= 1; s--; }
	return sg | ((uint32_t)(150 + s) << 23) | (mag & 0x007FFFFFu);
}
/* b / k for k = 10 (s = 3) or 100 (s = 6), same bits as v / 10.0f or v / 100.0f */
static uint32_t div_bits(uint32_t b, uint32_t k, int s){
	uint32_t M = (1u << 23) | (b & 0x007FFFFFu), N, R;
	if (!b) return 0;
	if ((M << s) / k < (1u << 23)) s++;
	N = (M << s) / k; R = (M << s) % k;
	if (2 * R > k || (2 * R == k && (N & 1))) N++;    /* cannot reach 2^24 */
	return (b & 0x80000000u) | ((((b >> 23) & 0xFFu) - s) << 23) | (N & 0x007FFFFFu);
}
/* float32 bits -> nearest int (halves away from zero); INT32_MIN for NaN, inf, |v| >= 2^31 */
static int32_t f2i_round(uint32_t b){
	int e = (int)((b >> 23) & 0xFFu) - 127;
	uint32_t m = (b & 0x007FFFFFu) | 0x00800000u, r;
	if (e > 30) return (int32_t)0x80000000u;
	r = e < -1 ? 0 : e >= 23 ? m << (e - 23) : ((m >> (22 - e)) + 1) >> 1;
	return (b >> 31) ? -(int32_t)r : (int32_t)r;
}

/* the datapoint's value as float32 bits (was: float dp_float) */
static uint32_t dp_float_bits(int j){
	const dpinfo_t *i = dp_info(j);
	uint32_t v = i2f_bits(g_dp[j].val);
	return !i ? v : (i->flags & DPF_CENTI) ? div_bits(v, 100, 6) : (i->flags & DPF_DECI) ? div_bits(v, 10, 3) : v;
}

/* thermostat: state + setpoint required, room temperature optional */
static int clim_state(void){ return stove_find(DP_KEY('J', DPID_STATE)); }
static int clim_sp(void){ int j = stove_find(DP_KEY('B', DPID_SETPOINT)); return j >= 0 ? j : stove_find(DP_KEY('B', DPID_SETPOINT2)); }
static int clim_room(void){ int j = stove_find(DP_KEY('J', DPID_ROOM_TEMP)); return j >= 0 ? j : stove_find(DP_KEY('J', DPID_ROOM_TEMP2)); }
static int clim_avail(void){ return !stove_link_readonly() && clim_state() >= 0 && clim_sp() >= 0; }
static int clim_uses(int j){ return j == clim_state() || j == clim_sp() || j == clim_room(); }
/* stove state code -> thermostat mode (what the stove is heading for) and action */
static uint32_t st_mode(uint32_t s){ return (s == 0 || s == 7 || s == 8 || s == 9) ? CLIMATE_OFF : CLIMATE_HEAT; }
static uint32_t st_action(uint32_t s){
	if (s == 0 || s == 8 || s == 9) return ACTION_OFF;
	if (s == 7) return ACTION_FAN;       /* extinguishing: fans still running */
	if (s == 1 || s == 11) return ACTION_IDLE;
	return ACTION_HEATING;
}

/* ---- clients ---- */
#define NAPI    2
#define TX_ROOM 160             /* worst-case size of one queued message (= gScratch) */
typedef struct {
	SOCKET   s;
	uint8_t  used, subscribed, busy;
	uint8_t  closing;            /* close ourselves once the tx queue drained */
	uint8_t  pinged;             /* we asked "still there?" and wait for any data */
	int16_t  list_pos;           /* -1 idle, else next entity to list        */
	int16_t  state_pos;          /* -1 idle, else next entity for a full dump */
	uint16_t rxlen, txlen;
	uint16_t session;            /* driver session id at accept (ids get reused) */
	uint32_t last;               /* ms of the last socket event (stale-slot reaper) */
	uint32_t txat;               /* ms of the last send() */
	uint8_t  enc;                /* 0 plaintext / not known yet, 1 Noise handshake, 2 Noise ready */
	noise_t  ns;
	uint8_t  rx[256];
	uint8_t  tx[1024];           /* one WINC send(); larger sends get truncated */
} apicli_t;

/* Home Assistant pings only after ~20 s without a value from us, so its silence
   is normal while values change. After 60 s without data we ping; no answer
   within another 60 s means the client is gone and we close. A slot without any event for
   longer lost its socket; it is closed only if still ours (see portal.c). */
#define API_RECV_TMO 60000u
#define API_STALE_MS 90000u
#define API_SEND_TMO 2000u      /* no SEND event by then: carry on without it */

static apicli_t gCli[NAPI];
static SOCKET   gApi = -1;
static int8_t gApiOk;      /* 1 = listening, 0 = not yet, -1 = failed */
static uint8_t  gMac[6];
static char     gMacStr[18];
static uint32_t gNow;           /* ms, updated by esphome_tick() */

/* ---- helpers ---- */
static apicli_t *cli_find(SOCKET s){ int i; for(i=0;i<NAPI;i++) if(gCli[i].used&&gCli[i].s==s) return &gCli[i]; return 0; }
static apicli_t *cli_alloc(SOCKET s){ int i; for(i=0;i<NAPI;i++) if(!gCli[i].used){ memset(&gCli[i],0,sizeof(gCli[i])); gCli[i].used=1; gCli[i].s=s; gCli[i].session=sock_session(s); gCli[i].list_pos=-1; gCli[i].state_pos=-1; gCli[i].last=gNow; return &gCli[i]; } return 0; }
static void cli_free(apicli_t *c){ c->used=0; }
void esphome_forget_sock(int8_t sock){ int i; for(i=0;i<NAPI;i++) if(gCli[i].used&&gCli[i].s==sock) gCli[i].used=0; }
static int  room(apicli_t *c){ return (int)sizeof(c->tx) - (int)c->txlen >= TX_ROOM; }

static void hex2(char *o, uint8_t v){ static const char h[]="0123456789abcdef"; o[0]=h[v>>4]; o[1]=h[v&0xf]; }
static void build_mac_str(void){
	int i, o=0;
	for (i=0;i<6;i++){ hex2(gMacStr+o,gMac[i]); o+=2; if(i<5) gMacStr[o++]=':'; }
	gMacStr[o]=0;
}

/* "J30006" (name) or "j30006" (object_id) for a datapoint key */
static void dp_label(char *o, uint32_t key, int lower){
	char l = DP_LETTER(key);
	uint32_t id = DP_ID(key), div = 10000u;
	int n = 0;
	if (lower && l >= 'A' && l <= 'Z') l = (char)(l - 'A' + 'a');
	o[n++] = l;
	while (div > 1u && id < div) { o[n++] = '0'; div /= 10u; }   /* zero-pad to 5 digits */
	{ char t[10]; int k = 0; do { t[k++] = (char)('0' + id % 10u); id /= 10u; } while (id);
	  while (k) o[n++] = t[--k]; }
	o[n] = 0;
}

/* append one framed message to the client tx buffer */
static void enq(apicli_t *c, uint32_t type, const uint8_t *payload, uint16_t plen){
	pbuf f; uint16_t i;
	if (c->enc) {   /* Noise: 0x01, length, encrypted(type, length, payload) + tag */
		uint8_t *o = c->tx + c->txlen;
		uint16_t n = (uint16_t)(4 + plen + 16);
		if (c->enc != 2 || 3 + n > (int)(sizeof(c->tx) - c->txlen)) return;   /* dropped (overflow) */
		o[0] = 0x01; o[1] = (uint8_t)(n >> 8); o[2] = (uint8_t)n;
		o[3] = (uint8_t)(type >> 8); o[4] = (uint8_t)type; o[5] = (uint8_t)(plen >> 8); o[6] = (uint8_t)plen;
		memcpy(o + 7, payload, plen);
		noise_encrypt(&c->ns, o + 3, 4 + plen);
		c->txlen += (uint16_t)(3 + n);
		return;
	}
	pb_init(&f, c->tx + c->txlen, (uint16_t)(sizeof(c->tx) - c->txlen));
	pb_u8(&f, 0x00);
	pb_varint(&f, plen);
	pb_varint(&f, type);
	for (i=0;i<plen;i++) pb_u8(&f, payload[i]);
	if (f.len <= (uint16_t)(sizeof(c->tx) - c->txlen)) c->txlen += f.len;  /* else dropped (overflow) */
}

static void flush(apicli_t *c){
	if (c->busy || c->txlen==0) return;
	c->busy = 1;
	c->txat = gNow;
	if (send(c->s, c->tx, c->txlen, 0) == SOCK_ERR_NO_ERROR) c->txlen = 0;   /* else again after API_SEND_TMO */
}

/* ---- message builders (into a shared scratch payload) ---- */
static uint8_t gScratch[160];

static void send_hello(apicli_t *c){
	pbuf p; pb_init(&p, gScratch, sizeof(gScratch));
	pb_varint_field(&p, 1, API_VER_MAJOR);
	pb_varint_field(&p, 2, API_VER_MINOR);
	pb_string(&p, 3, "4Heat-ESPHome");
	pb_string(&p, 4, "4heat-esphome");
	enq(c, MT_HELLO_RESP, gScratch, p.len);
}
static void send_devinfo(apicli_t *c){
	pbuf p; pb_init(&p, gScratch, sizeof(gScratch));
	pb_string(&p, 2, "4heat-esphome");
	pb_string(&p, 3, gMacStr);
	pb_string(&p, 4, "2026.1.0-4heat");
	pb_string(&p, 6, "SAMW25");
	pb_string(&p, 8, "xylenc4.4heat-esphome");   /* project_name (author.project) */
	pb_string(&p, 9, FW_VERSION);                /* project_version */
	pb_string(&p, 12, "4Heat (custom firmware)");
	pb_string(&p, 13, "4Heat-ESPHome");
	enq(c, MT_DEVINFO_RESP, gScratch, p.len);
}

static void put_category(pbuf *p, uint32_t field, const dpinfo_t *i){
	if (!i) return;
	if (i->flags & DPF_DIAG) pb_varint_field(p, field, EC_DIAGNOSTIC);
	else if (i->flags & DPF_CONFIG) pb_varint_field(p, field, EC_CONFIG);
}
static const char *dev_class(const dpinfo_t *i){
	return !i ? 0 : (i->flags & DPF_TEMP) ? "temperature" : (i->flags & DPF_PRESSURE) ? "pressure" : 0;
}

static void list_dp(apicli_t *c, pbuf *p, int j){
	const dpinfo_t *i = dp_info(j);
	uint32_t key = g_dp[j].key;
	const char *own = dpname_get(key);
	if (is_bits(j) && !stove_bit_on(j, STOVE_BYTE)) return;
	/* unknown IDs are disabled, unless the user named or chose them */
	int k = prim_kind(j), off = own || stove_user_set() ? 0 : i ? (i->flags & DPF_DISABLED) != 0 : 1;
	char oid[12], name[12];
	dp_label(oid, key, 1); dp_label(name, key, 0);
	pb_string(p, 1, i ? i->oid : oid);
	pb_fixed32(p, 2, (k == DPK_SELECT || k == DPK_NUMBER) ? key | KEY_NUMBER_BIT : key);
	pb_string(p, 3, own ? own : i ? i->name : name);
	if (i) pb_opt_string(p, 5, i->icon);
	if (k == DPK_SENSOR) {
		const char *u = dpname_unit(key);
		pb_opt_string(p, 6, u ? u : i ? i->unit : 0);
		if (i && (i->flags & DPF_CENTI)) pb_varint_field(p, 7, (i->flags & DPF_TEMP) ? 1 : 2);   /* decimals */
		if (i && (i->flags & DPF_DECI)) pb_varint_field(p, 7, 1);
		pb_opt_string(p, 9, u ? 0 : dev_class(i));    /* an own unit is free text: no device class to check it against */
		pb_varint_field(p, 10, SC_MEASUREMENT);
		pb_opt_bool(p, 12, off);
		put_category(p, 13, i);
		enq(c, MT_LIST_SENSOR, gScratch, p->len);
	} else if (k == DPK_TEXT) {
		pb_opt_bool(p, 6, off);
		put_category(p, 7, i);
		enq(c, MT_LIST_TEXT, gScratch, p->len);
	} else if (k == DPK_SELECT) {
		uint8_t v;
		for (v = 0; v < i->nopts; v++) pb_string(p, 6, i->opts[v].text);
		pb_opt_bool(p, 7, off);
		put_category(p, 8, i);
		enq(c, MT_LIST_SELECT, gScratch, p->len);
	} else {                                          /* DPK_NUMBER */
		int32_t lo = i->min, hi = i->max;
		const char *u = dpname_unit(key);
		dpname_lim(key, &lo, &hi);
		pb_opt_float(p, 6, i2f_bits(lo));
		pb_float(p, 7, i2f_bits(hi));
		pb_float(p, 8, 0x3F800000u);                  /* 1.0f */
		pb_opt_bool(p, 9, off);
		put_category(p, 10, i);
		pb_opt_string(p, 11, u ? u : i->unit);
		pb_varint_field(p, 12, NUMBER_MODE_BOX);
		pb_opt_string(p, 13, u ? 0 : dev_class(i));
		enq(c, MT_LIST_NUMBER, gScratch, p->len);
	}
}

/* the bit's own name, else the table's names for a DPF_BITS datapoint, else "<name> bit 3" */
static void list_bit(apicli_t *c, int j, int b){
	const dpinfo_t *i = dp_info(j);
	int tb = i && (i->flags & DPF_BITS) && i->opts;
	const char *own = dpname_get(g_dp[j].key), *ob = dpname_get(DP_BITKEY(g_dp[j].key, b));
	/* oid holds a table oid (at most 27, "room_thermostat_temperature") plus
	   "_<bit>" = 30 bytes; name holds a table name (at most 45, "THS407 maximum
	   flow temperature (unconfirmed)") plus " bit <n>" = 52 bytes, a user name
	   (DPNAME_LEN = 32) plus " bit <n>" = 39, or a DPF_BITS opts text (<= 40)
	   with no suffix.  The old sizes (24 and DPNAME_LEN+8 = 40) were smaller
	   than the 30/52 bounds, so strcpy/strcat ran off the end and crashed the
	   Cortex-M0+ stack whenever a long entry was published as bitwise. */
	char oid[32], name[56];
	pbuf p;
	if (!stove_bit_on(j, b)) return;
	pb_init(&p, gScratch, sizeof(gScratch));
	if (i) strcpy(oid, i->oid); else dp_label(oid, g_dp[j].key, 1);
	strcat(oid, "_0"); oid[strlen(oid)-1] = (char)('0' + b);
	if (ob) strcpy(name, ob);
	else if (tb) strcpy(name, i->opts[b].text);
	else {
		if (own) strcpy(name, own); else if (i) strcpy(name, i->name); else dp_label(name, g_dp[j].key, 0);
		strcat(name, " bit 0"); name[strlen(name)-1] = (char)('0' + b);
	}
	pb_string(&p, 1, oid);
	pb_fixed32(&p, 2, KEY_BIT(g_dp[j].key, b));
	pb_string(&p, 3, name);
	pb_opt_bool(&p, 7, tb && !ob && !stove_user_set() && !(i->min >> b & 1));   /* disabled_by_default */
	enq(c, MT_LIST_BINARY, gScratch, p.len);
}
static void send_bit_state(apicli_t *c, int j, int b){
	pbuf p;
	if (!stove_bit_on(j, b)) return;
	pb_init(&p, gScratch, sizeof(gScratch));
	pb_fixed32(&p, 1, KEY_BIT(g_dp[j].key, b));
	if (g_dp[j].valid) pb_opt_bool(&p, 2, (uint32_t)g_dp[j].val >> b & 1);
	else               pb_varint_field(&p, 3, 1);
	enq(c, MT_STATE_BINARY, gScratch, p.len);
}
static void send_list_idx(apicli_t *c, int idx){
	static const char *const btn_oid[NBTN]  = { "power_on", "power_off", "unblock" };
	static const char *const btn_name[NBTN] = { "Power on", "Power off", "Unblock" };
	static const char *const btn_icon[NBTN] = { "mdi:power", "mdi:power-off", "mdi:lock-open-variant" };
	pbuf p; pb_init(&p, gScratch, sizeof(gScratch));
	if (idx >= idx_bits()) { int j = nth_bits((idx - idx_bits()) / 8); if (j >= 0) list_bit(c, j, (idx - idx_bits()) % 8); return; }
	if (idx < NBTN) {                                 /* stove command buttons */
		int b = idx;
		if (stove_link_readonly()) return;
		pb_string(&p, 1, btn_oid[b]);
		pb_fixed32(&p, 2, KEY_BTN_ON + (uint32_t)b);
		pb_string(&p, 3, btn_name[b]);
		pb_string(&p, 5, btn_icon[b]);
		enq(c, MT_LIST_BUTTON, gScratch, p.len);
	} else if (idx == IDX_LED) {                      /* LED brightness (number) */
		pb_string(&p, 1, "led_brightness");
		pb_fixed32(&p, 2, KEY_LED_BRIGHTNESS);
		pb_string(&p, 3, "LED brightness");
		pb_string(&p, 5, "mdi:led-on");
		pb_float(&p, 7, 0x42C80000u);                  /* 100.0f, min 0 = default */
		pb_float(&p, 8, 0x3F800000u);                  /* 1.0f */
		pb_varint_field(&p, 10, EC_CONFIG);
		pb_string(&p, 11, "%");
		pb_varint_field(&p, 12, NUMBER_MODE_SLIDER);
		enq(c, MT_LIST_NUMBER, gScratch, p.len);
	} else if (idx == IDX_WEB) {                      /* web interface on/off */
		pb_string(&p, 1, "web_interface");
		pb_fixed32(&p, 2, KEY_WEB);
		pb_string(&p, 3, "Web interface");
		pb_string(&p, 5, "mdi:web");
		pb_varint_field(&p, 8, EC_CONFIG);
		enq(c, MT_LIST_SWITCH, gScratch, p.len);
	} else if (idx == IDX_CLIMATE) {                  /* thermostat */
		const dpinfo_t *i;
		int sp = clim_sp();
		if (!clim_avail()) return;
		i = dp_info(sp);
		pb_string(&p, 1, "stove");
		pb_fixed32(&p, 2, KEY_CLIMATE);
		pb_string(&p, 3, "Stove");
		pb_opt_bool(&p, 5, clim_room() >= 0);         /* supports_current_temperature */
		pb_varint_field(&p, 7, CLIMATE_OFF);          /* supported_modes */
		pb_varint_field(&p, 7, CLIMATE_HEAT);
		pb_float(&p, 8, i2f_bits(i ? i->min : 5));
		pb_float(&p, 9, i2f_bits(i ? i->max : 35));
		pb_float(&p, 10, 0x3F800000u);                /* 1.0f */
		pb_varint_field(&p, 12, 1);                   /* supports_action */
		pb_string(&p, 19, "mdi:fireplace");
		pb_float(&p, 21, (dp_info(clim_room()) && (dp_info(clim_room())->flags & DPF_CENTI)) ? 0x3DCCCCCDu : 0x3F800000u);   /* 0.1f : 1.0f */
		enq(c, MT_LIST_CLIMATE, gScratch, p.len);
	} else if (idx >= IDX_DP0 + (int)g_dp_count) {    /* raw parameter control (number) */
		char oid[16], name[DPNAME_LEN + 8];
		const char *own;
		int j = nth_raw(idx - IDX_DP0 - (int)g_dp_count);
		uint32_t key;
		if (j < 0) return;
		key = g_dp[j].key;
		dp_label(oid, key, 1); dp_label(name, key, 0);
		own = dpname_get(key);
		if (own) strcpy(name, own);
		strcat(oid, "_set"); strcat(name, " set");
		pb_string(&p, 1, oid);
		pb_fixed32(&p, 2, key | KEY_NUMBER_BIT);
		pb_string(&p, 3, name);
		pb_string(&p, 5, "mdi:pencil");
		{
			int32_t lo = 0, hi = (int32_t)NUMBER_MAX;
			const char *u = dpname_unit(key);
			dpname_lim(key, &lo, &hi);
			pb_opt_float(&p, 6, i2f_bits(lo));
			pb_float(&p, 7, i2f_bits(hi));
			pb_opt_string(&p, 11, u);
		}
		pb_float(&p, 8, 0x3F800000u);                 /* 1.0f */
		pb_varint_field(&p, 9, 1);                    /* disabled_by_default */
		pb_varint_field(&p, 10, EC_CONFIG);
		pb_varint_field(&p, 12, NUMBER_MODE_BOX);
		enq(c, MT_LIST_NUMBER, gScratch, p.len);
	} else list_dp(c, &p, idx - IDX_DP0);
}

static void send_raw_number_state(apicli_t *c, int j){
	pbuf p; dp_t *d = &g_dp[j];
	pb_init(&p, gScratch, sizeof(gScratch));
	pb_fixed32(&p, 1, d->key | KEY_NUMBER_BIT);
	if (d->valid) pb_opt_float(&p, 2, i2f_bits(d->val));
	else          pb_varint_field(&p, 3, 1);
	enq(c, MT_STATE_NUMBER, gScratch, p.len);
}

static void send_climate_state(apicli_t *c){
	pbuf p; int st = clim_state(), sp = clim_sp(), rt = clim_room();
	if (!clim_avail()) return;
	pb_init(&p, gScratch, sizeof(gScratch));
	pb_fixed32(&p, 1, KEY_CLIMATE);
	if (!g_dp[st].valid) { pb_varint_field(&p, 17, 1); enq(c, MT_STATE_CLIMATE, gScratch, p.len); return; }
	pb_opt_varint(&p, 2, st_mode(g_dp[st].val));
	if (rt >= 0 && g_dp[rt].valid) pb_opt_float(&p, 3, dp_float_bits(rt));
	if (g_dp[sp].valid) pb_opt_float(&p, 4, i2f_bits(g_dp[sp].val));
	pb_opt_varint(&p, 8, st_action(g_dp[st].val));
	enq(c, MT_STATE_CLIMATE, gScratch, p.len);
}

static void send_state_idx(apicli_t *c, int idx){
	pbuf p; pb_init(&p, gScratch, sizeof(gScratch));
	if (idx == IDX_LED) {
		pb_fixed32(&p, 1, KEY_LED_BRIGHTNESS);
		pb_opt_float(&p, 2, i2f_bits(led_brightness()));
		enq(c, MT_STATE_NUMBER, gScratch, p.len);
		return;
	}
	if (idx == IDX_CLIMATE) { send_climate_state(c); return; }
	if (idx == IDX_WEB) {
		pb_fixed32(&p, 1, KEY_WEB);
		pb_varint_field(&p, 2, !web_off());
		enq(c, MT_STATE_SWITCH, gScratch, p.len);
		return;
	}
	if (idx < IDX_DP0) return;                       /* buttons have no state */
	if (idx >= idx_bits()) { int j = nth_bits((idx - idx_bits()) / 8); if (j >= 0) send_bit_state(c, j, (idx - idx_bits()) % 8); return; }
	if (idx >= IDX_DP0 + (int)g_dp_count) {          /* raw number control */
		int j = nth_raw(idx - IDX_DP0 - (int)g_dp_count);
		if (j >= 0) send_raw_number_state(c, j);
		return;
	}
	{
		int j = idx - IDX_DP0, k = prim_kind(j);
		dp_t *d = &g_dp[j];
		if (is_bits(j) && !stove_bit_on(j, STOVE_BYTE)) return;
		if (k == DPK_SENSOR || k == DPK_NUMBER) {
			pb_fixed32(&p, 1, k == DPK_NUMBER ? d->key | KEY_NUMBER_BIT : d->key);
			if (d->valid) pb_opt_float(&p, 2, dp_float_bits(j));
			else          pb_varint_field(&p, 3, 1);   /* missing_state: not received yet */
			enq(c, k == DPK_NUMBER ? MT_STATE_NUMBER : MT_STATE_SENSOR, gScratch, p.len);
		} else {                                      /* text sensor / select */
			const char *t = d->valid ? dpinfo_text(dp_info(j), d->val) : 0;
			char code[20];
			pb_fixed32(&p, 1, k == DPK_SELECT ? d->key | KEY_NUMBER_BIT : d->key);
			if (!t && d->valid && k == DPK_TEXT) {    /* code without text: "Code 35" */
				uint32_t v = d->val; int n = 5, q = 0; char r[10];
				memcpy(code, "Code ", 5);
				if (d->val < 0) { code[n++] = '-'; v = 0u - v; }
				do { r[q++] = (char)('0' + v % 10u); v /= 10u; } while (v);
				while (q) code[n++] = r[--q];
				code[n] = 0; t = code;
			}
			if (t) pb_string(&p, 2, t);
			else   pb_varint_field(&p, 3, 1);
			enq(c, k == DPK_SELECT ? MT_STATE_SELECT : MT_STATE_TEXT, gScratch, p.len);
		}
	}
}

/* all states of datapoint j: its entity, its raw number, its bits */
static void send_dp_states(apicli_t *c, int j){
	send_state_idx(c, IDX_DP0 + j);
	if (has_raw_number(j) && room(c)) send_raw_number_state(c, j);
	if (is_bits(j) && room(c)) { int b; for (b=0;b<8;b++) send_bit_state(c, j, b); }   /* 8 x 11 bytes */
}

/* queue as much of a pending entity list / state dump as fits */
static void pump(apicli_t *c){
	int ne;
	if (c->list_pos < 0 && c->state_pos < 0) return;
	ne = nent();                                  /* once: it looks up every datapoint */
	while (c->list_pos >= 0 && room(c)) {
		if (c->list_pos < ne) send_list_idx(c, c->list_pos++);
		else { enq(c, MT_LIST_DONE, gScratch, 0); c->list_pos = -1; }
	}
	while (c->list_pos < 0 && c->state_pos >= 0 && room(c)) {
		if (c->state_pos < ne) send_state_idx(c, c->state_pos++);
		else c->state_pos = -1;
	}
}

/* decoded command request: 32-bit and varint fields by number, field 2 as string */
#define CMD_NF 25
typedef struct { uint32_t v[CMD_NF]; const uint8_t *str; uint32_t slen; } cmd_t;
static void cmd_decode(const uint8_t *p, uint32_t n, cmd_t *m){
	uint32_t i = 0;
	memset(m, 0, sizeof(*m));
	while (i < n) {
		uint32_t tag = 0, sh = 0, f;
		while (i < n) { uint8_t b = p[i++]; tag |= (uint32_t)(b & 0x7f) << sh; sh += 7; if (!(b & 0x80)) break; }
		f = tag >> 3;
		if ((tag & 7) == 5 && i + 4 <= n) {               /* 32-bit */
			uint32_t u = (uint32_t)p[i] | (uint32_t)p[i+1] << 8 | (uint32_t)p[i+2] << 16 | (uint32_t)p[i+3] << 24;
			if (f < CMD_NF) m->v[f] = u;
			i += 4;
		} else if ((tag & 7) == 0) {                      /* varint */
			uint32_t u = 0; sh = 0;
			while (i < n) { uint8_t b = p[i++]; u |= (uint32_t)(b & 0x7f) << sh; sh += 7; if (!(b & 0x80)) break; }
			if (f < CMD_NF) m->v[f] = u;
		} else if ((tag & 7) == 2) {                      /* length-delimited */
			uint32_t len = 0; sh = 0;
			while (i < n) { uint8_t b = p[i++]; len |= (uint32_t)(b & 0x7f) << sh; sh += 7; if (!(b & 0x80)) break; }
			if (len > n - i) return;
			if (f == 2) { m->str = p + i; m->slen = len; }
			i += len;
		} else return;
	}
}
/* write a B parameter if it is in range; otherwise make the control snap back.
   v is the raw IEEE-754 bits of the value the control asked for. */
static void write_param(int j, int32_t v){
	const dpinfo_t *i = dp_info(j);
	int32_t lo = 0, hi = NUMBER_MAX, l, h;
	if (is_control(j) && i->kind == DPK_NUMBER) { lo = i->min; hi = i->max; }
	if (dpname_lim(g_dp[j].key, &l, &h)) { lo = l; hi = h; }   /* the user's limits */
	if (v >= lo && v <= hi && stove_link_write('B', DP_ID(g_dp[j].key), (uint32_t)v) == 0)
		mb_log("esphome: parameter write queued");
	else g_dp[j].dirty = 1;
}

static void handle_command(uint32_t type, const uint8_t *payload, uint32_t plen){
	cmd_t m; uint32_t key; int j;
	cmd_decode(payload, plen, &m);
	key = m.v[1];
	if (type == MT_BUTTON_CMD) {
		uint32_t id = key == KEY_BTN_ON ? STOVE_CMD_ON : key == KEY_BTN_OFF ? STOVE_CMD_OFF :
		              key == KEY_BTN_UNBLOCK ? STOVE_CMD_UNBLOCK : 0;
		if (id) { stove_link_write('J', id, 1); mb_log("esphome: stove command"); }
	} else if (type == MT_CLIMATE_CMD) {
		if (key != KEY_CLIMATE || !clim_avail()) return;
		if (m.v[2]) {                                 /* has_mode */
			if (m.v[3] == CLIMATE_HEAT) stove_link_write('J', STOVE_CMD_ON, 1);
			else if (m.v[3] == CLIMATE_OFF) stove_link_write('J', STOVE_CMD_OFF, 1);
			mb_log("esphome: thermostat mode");
		}
		if (m.v[4]) write_param(clim_sp(), f2i_round(m.v[5]));   /* has_target_temperature */
		gClimPush = 1;                                /* confirm, or snap back */
	} else if (key == KEY_WEB && type == MT_SWITCH_CMD) {
		if (web_set(m.v[2] != 0)) mb_log(m.v[2] ? "esphome: web interface on" : "esphome: web interface off");
		gWebPush = 1;
	} else if (key == KEY_LED_BRIGHTNESS && type == MT_NUMBER_CMD) {
		int32_t v = f2i_round(m.v[2]);
		if (v >= 0 && v <= 100) led_set_brightness((uint8_t)v);
		gLedPush = 1;                                 /* confirm (or snap back) in HA */
	} else if ((key & KEY_NUMBER_BIT) && DP_LETTER(key & ~KEY_NUMBER_BIT) == 'B' &&
	           (j = stove_find(key & ~KEY_NUMBER_BIT)) >= 0) {
		if (type == MT_NUMBER_CMD) write_param(j, f2i_round(m.v[2]));
		else if (type == MT_SELECT_CMD && prim_kind(j) == DPK_SELECT) {
			int32_t v = dpinfo_code(dp_info(j), m.str, m.slen);
			if (v >= 0) write_param(j, v);
			else g_dp[j].dirty = 1;
		}
	}
}

/* ---- one decoded message ---- */
static void handle_msg(apicli_t *c, uint32_t type, const uint8_t *payload, uint32_t plen){
	MB.d2 = type;                         /* debug: last API msg type */
	switch (type){
	case MT_HELLO_REQ:   send_hello(c); break;
	case MT_AUTH_REQ:    enq(c, MT_AUTH_RESP, gScratch, 0); break;   /* invalid_password=false */
	case MT_DEVINFO_REQ: send_devinfo(c); break;
	case MT_LIST_REQ:    c->list_pos = 0; break;
	case MT_SUBSCRIBE:   c->subscribed = 1; c->state_pos = 0; srv_check_ha(gNow); break;
	case MT_PING_REQ:    enq(c, MT_PING_RESP, gScratch, 0); break;
	case MT_BUTTON_CMD:
	case MT_NUMBER_CMD:
	case MT_SELECT_CMD:
	case MT_SWITCH_CMD:
	case MT_CLIMATE_CMD: handle_command(type, payload, plen); break;
	case MT_DISCONNECT_REQ:
		/* Reply, then close from OUR side once it is sent. If the client closes
		   first, the WINC frees the socket id early and can hand it to the next
		   connection before our close lands, which mixes the two connections. */
		c->list_pos = -1; c->state_pos = -1; c->subscribed = 0;
		enq(c, MT_DISCONNECT_RESP, gScratch, 0);
		c->closing = 1;
		break;
	default: break;   /* ignore unknown / fire-and-forget requests */
	}
}

/* decode a varint from buf/avail; returns #bytes, or 0 if incomplete */
static int vdec(const uint8_t *buf, int avail, uint32_t *out){
	uint32_t v=0; int i=0, sh=0;
	while (i<avail && i<5){ uint8_t b=buf[i++]; v|=(uint32_t)(b&0x7f)<<sh; if(!(b&0x80)){ *out=v; return i; } sh+=7; }
	return 0;
}

/* parse as many complete frames as are buffered, then compact leftover */
/* raw Noise frame: 0x01, length, data */
static void noise_raw(apicli_t *c, const uint8_t *d, uint16_t n){
	uint8_t *o = c->tx + c->txlen;
	if (3 + n > (int)(sizeof(c->tx) - c->txlen)) return;
	o[0] = 0x01; o[1] = (uint8_t)(n >> 8); o[2] = (uint8_t)n;
	memcpy(o + 3, d, n);
	c->txlen += (uint16_t)(3 + n);
}

/* Encrypted connection (noise.h): the client's hello (empty frame), then its
   handshake (0x00 + 48 bytes), then encrypted messages. */
static void parse_noise(apicli_t *c){
	int off = 0;
	while (c->rxlen - off >= 3){
		uint8_t *f = c->rx + off;
		int n = f[1] << 8 | f[2];
		if (f[0] != 0x01 || 3 + n > (int)sizeof(c->rx)){ c->closing = 1; off = c->rxlen; break; }
		if (c->rxlen - off < 3 + n) break;                 /* incomplete */
		f += 3;
		if (c->enc == 1 && n == 0) {                       /* hello: protocol 1, our name (the MAC is optional) */
			static const uint8_t hello[] = "\x01" "4heat-esphome";
			noise_raw(c, hello, sizeof(hello));             /* includes the name's 0 */
		} else if (c->enc == 1) {
			const uint8_t *psk = apikey_get();
			uint8_t out[49];
			out[0] = 0x00;
			if (psk && n == 49 && f[0] == 0x00 && noise_handshake(&c->ns, psk, f + 1, 48, out + 1)) {
				noise_raw(c, out, 49);
				c->enc = 2;
				mb_log("esphome: encrypted");
			} else {
				noise_raw(c, (const uint8_t *)"\x01" "Handshake MAC failure", 22);
				c->closing = 1;
				mb_log("esphome: wrong key");
			}
		} else if (n >= 20 && noise_decrypt(&c->ns, f, n)) {
			handle_msg(c, (uint32_t)(f[0] << 8 | f[1]), f + 4, (uint32_t)(f[2] << 8 | f[3]));
		} else { c->closing = 1; off = c->rxlen; break; }
		off += 3 + n;
	}
	if (off > 0){
		c->rxlen -= off;
		if (c->rxlen) memmove(c->rx, c->rx + off, c->rxlen);
	}
	pump(c);
	flush(c);
}

static void parse_frames(apicli_t *c){
	int off=0;
	if (!c->enc && c->rxlen && apikey_get()) {
		if (c->rx[0] == 0x01) c->enc = 1;                  /* a client with the key */
		else {                                             /* plaintext client: ask for the key */
			static const uint8_t need[] = { 0x01, 0x00, 0x00 };
			memcpy(c->tx + c->txlen, need, 3); c->txlen += 3;
			c->closing = 1; c->rxlen = 0;
			flush(c);
			return;
		}
	}
	if (c->enc) { parse_noise(c); return; }
	while (off < c->rxlen){
		int rem = c->rxlen - off;
		uint32_t plen, type; int lb, tb;
		if (c->rx[off] != 0x00){ off = c->rxlen; break; }   /* desync: drop */
		lb = vdec(c->rx+off+1, rem-1, &plen);
		if (!lb) break;                                     /* need more */
		tb = vdec(c->rx+off+1+lb, rem-1-lb, &type);
		if (!tb) break;
		{ int hdr = 1+lb+tb;
		  if (rem < hdr + (int)plen) break;                 /* payload incomplete */
		  handle_msg(c, type, c->rx+off+hdr, plen);
		  off += hdr + plen; }
	}
	if (off > 0){
		c->rxlen -= off;
		if (c->rxlen) memmove(c->rx, c->rx+off, c->rxlen);
	}
	pump(c);
	flush(c);
}

/* ---- public ---- */
static uint8_t  gRenamed;
static uint32_t gRenamedAt;
void esphome_renamed(void){ gRenamed = 1; gRenamedAt = gNow; }
/* the key changed: every client must connect again (with the new key) */
void esphome_drop_all(void){ int i; for (i=0;i<NAPI;i++) if (gCli[i].used) { close(gCli[i].s); cli_free(&gCli[i]); } }

/* Home Assistant clients connected and subscribed (link LED) */
int esphome_clients(void){ int i, n = 0; for (i=0;i<NAPI;i++) if (gCli[i].used && gCli[i].subscribed) n++; return n; }

/* datapoints known (discovered or remembered), and not of another board */
int esphome_ready(void){ return g_dp_count > 0 && (g_link_state != LINK_SCAN || stove_link_known_board()); }

int esphome_listening(void){ return gApiOk; }

void esphome_start(void){
	struct sockaddr_in a;
	int i;
	for (i=0;i<NAPI;i++) gCli[i].used=0;
	m2m_wifi_get_mac_address(gMac);
	build_mac_str();
	memset(&a,0,sizeof(a));
	a.sin_family=AF_INET; a.sin_addr.s_addr=0; a.sin_port=_htons(6053);
	gApi = socket(AF_INET, SOCK_STREAM, 0);
	gApiOk = gApi >= 0 ? 0 : -1;
	if (gApi >= 0) bind(gApi, (struct sockaddr*)&a, sizeof(a));
	mb_log("esphome: api up :6053");
}

/* Close the listener and all clients (Wi-Fi link lost). esphome_start()
   opens them again on the next IP. */
void esphome_stop(void){
	int i;
	for (i=0;i<NAPI;i++) if (gCli[i].used) { close(gCli[i].s); cli_free(&gCli[i]); }
	if (gApi >= 0) { close(gApi); gApi = -1; }
	gApiOk = 0;
}

int esphome_owns(int8_t sock){
	if (gApi>=0 && sock==gApi) return 1;
	return cli_find(sock) != 0;
}

static void tx_done(apicli_t *c){
	c->busy = 0;
	pump(c);                            /* continue a paced list/state dump */
	flush(c);
	if (c->closing && !c->busy && c->txlen == 0) { close(c->s); cli_free(c); }
}

void esphome_sock_cb(int8_t sock, uint8_t u8Msg, void *pvMsg){
	if (sock == gApi){
		switch (u8Msg){
		case SOCKET_MSG_BIND: { tstrSocketBindMsg *m=(tstrSocketBindMsg*)pvMsg;
			if (m && m->status==0) { if (listen(gApi, 2) < 0) gApiOk = -1; }
			else gApiOk = -1; } break;
		case SOCKET_MSG_LISTEN: { tstrSocketListenMsg *m=(tstrSocketListenMsg*)pvMsg;
			gApiOk = (m && m->status==0) ? 1 : -1; } break;
		case SOCKET_MSG_ACCEPT: { tstrSocketAcceptMsg *acc=(tstrSocketAcceptMsg*)pvMsg;
			if (acc && acc->sock>=0){ apicli_t *c;
				/* the WINC reused this id: any slot still holding it is dead */
				esphome_forget_sock(acc->sock);
				portal_forget_sock(acc->sock);
				if (!esphome_ready()) { close(acc->sock); break; }   /* not before discovery */
				c=cli_alloc(acc->sock);
				if (!c) {                    /* all slots taken: the oldest is likely dead */
					int i, o = 0;
					for (i=1;i<NAPI;i++) if ((int32_t)(gCli[i].last - gCli[o].last) < 0) o = i;
					close(gCli[o].s); cli_free(&gCli[o]);
					mb_log("esphome: evicted oldest client");
					c=cli_alloc(acc->sock);
				}
				if (c) recv(c->s, c->rx, sizeof(c->rx), API_RECV_TMO);
				else   close(acc->sock); } } break;
		default: break;
		}
		return;
	}
	{
		apicli_t *c = cli_find(sock);
		if (!c) return;
		c->last = gNow;
		switch (u8Msg){
		case SOCKET_MSG_RECV: { tstrSocketRecvMsg *r=(tstrSocketRecvMsg*)pvMsg;
			if (!r || r->s16BufferSize<=0){
				/* Peer closed or reset (Home Assistant restarted, Wi-Fi dropped): the
				   WINC already freed the socket and may have handed its id to the
				   next connection, so a close() now would kill that one. Only our
				   own timeout leaves the socket open on the WINC side: close it. */
				if (r && r->s16BufferSize == SOCK_ERR_TIMEOUT) {
					if (!c->pinged && room(c)) {
						c->pinged = 1;
						enq(c, MT_PING_REQ, gScratch, 0);
						flush(c);
						recv(c->s, c->rx + c->rxlen, (uint16)(sizeof(c->rx) - c->rxlen), API_RECV_TMO);
						break;
					}
					close(c->s);
				}
				cli_free(c);
				mb_log("esphome: client gone");
				break; }
			/* recv was issued into rx + (old rxlen); new bytes land at rx[rxlen] */
			c->pinged = 0;
			if (c->subscribed) srv_check_ha(gNow);
			c->rxlen += (uint16_t)r->s16BufferSize;
			parse_frames(c);
			if (c->rxlen < sizeof(c->rx))
				recv(c->s, c->rx + c->rxlen, (uint16)(sizeof(c->rx) - c->rxlen), API_RECV_TMO);
			else { close(c->s); cli_free(c); }   /* oversized frame: drop connection */
			} break;
		case SOCKET_MSG_SEND:
			tx_done(c);
			break;
		default: break;
		}
	}
}

/* Push changed datapoint values; full refresh every 60 s; drop clients when
   the learned datapoint set changed so Home Assistant re-reads the entities. */
static uint32_t gLast, gLastFull;

void esphome_tick(uint32_t ms){
	int i, j;
	gNow = ms;
	for (i=0;i<NAPI;i++) if (gCli[i].used && gCli[i].busy && ms - gCli[i].txat > API_SEND_TMO) tx_done(&gCli[i]);
	for (i=0;i<NAPI;i++)
		if (gCli[i].used && ms - gCli[i].last > API_STALE_MS) {
			gCli[i].used = 0;
			mb_log(sock_close_session(gCli[i].s, gCli[i].session) ? "esphome: closed stale socket" : "esphome: reaped stale slot");
		}
	if (g_dp_set_changed) {
		g_dp_set_changed = 0;
		for (i=0;i<NAPI;i++) if (gCli[i].used) { close(gCli[i].s); cli_free(&gCli[i]); }
		mb_log("esphome: entity set changed, clients dropped");
		return;
	}
	if (gRenamed && ms - gRenamedAt >= 5000u) { gRenamed = 0; g_dp_set_changed = 1; return; }   /* several names in a row: one reconnect */
	if (ms - gLast < 2000) return;      /* every 2 s */
	gLast = ms;
	if (ms - gLastFull >= 60000) {      /* periodic full refresh (self-healing) */
		gLastFull = ms;
		for (i=0;i<NAPI;i++) if (gCli[i].used && gCli[i].subscribed && gCli[i].state_pos < 0) gCli[i].state_pos = 0;
	}
	for (i=0;i<NAPI;i++){
		apicli_t *c=&gCli[i];
		if (!c->used || !c->subscribed) continue;
		if (!web_paired()) web_set_paired();          /* once: from now on the switch counts */
		if (gLedPush && c->list_pos < 0 && room(c)) send_state_idx(c, IDX_LED);
		if (gWebPush && c->list_pos < 0 && room(c)) send_state_idx(c, IDX_WEB);
		if (c->list_pos < 0 && c->state_pos < 0) {
			int clim = gClimPush;
			for (j=0;j<(int)g_dp_count && room(c);j++) if (g_dp[j].dirty) {
				send_dp_states(c, j);
				if (clim_uses(j)) clim = 1;
			}
			if (clim && room(c)) send_climate_state(c);
		}
		pump(c);
		flush(c);
	}
	for (j=0;j<(int)g_dp_count;j++) g_dp[j].dirty = 0;
	gLedPush = 0; gClimPush = 0; gWebPush = 0;
}
