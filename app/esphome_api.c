/* ESPHome native API server (plaintext) — see esphome_api.h.
   Protocol (ESPHome 2026.x): frame = 0x00, varint payload_len, varint msg_type,
   payload. No handshake/auth for plaintext; we still answer a legacy
   Authentication/Connect (id 3) with id 4 for older Home Assistant builds.

   Connections are accepted only once the stove's datapoints are known (a set
   remembered in flash counts), so Home Assistant never links a partial device.

   Entities: Power on / Power off / Unblock buttons, an LED brightness slider, one
   sensor per stove datapoint learned at runtime (stove.c), and one number
   control per read/write (B) datapoint -- disabled by default in Home Assistant,
   since some B parameters are technical settings. When the learned set changes,
   all API clients are dropped so Home Assistant re-reads the entity list. */
#include <string.h>
#include "socket/include/socket.h"
#include "driver/include/m2m_types.h"
#include "driver/include/m2m_wifi.h"
#include "pb.h"
#include "dbg.h"
#include "stove.h"
#include "portal.h"
#include "esphome_api.h"
#include "stove_link.h"
#include "led.h"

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
#define MT_LIST_SENSOR    16
#define MT_LIST_DONE      19
#define MT_SUBSCRIBE      20
#define MT_STATE_SENSOR   25
#define MT_LIST_NUMBER    49
#define MT_STATE_NUMBER   50
#define MT_NUMBER_CMD     51
#define MT_LIST_BUTTON    61
#define MT_BUTTON_CMD     62

#define API_VER_MAJOR 1
#define API_VER_MINOR 10

/* firmware version, shown on Home Assistant's device page (DeviceInfo) */
#define FW_VERSION     "1.5.0"

#define KEY_BTN_ON     9u      /* datapoint keys have a letter in bits 24..31 */
#define KEY_BTN_OFF    10u
#define KEY_BTN_UNBLOCK 11u
#define KEY_LED_BRIGHTNESS 12u
#define KEY_NUMBER_BIT 0x80000000u   /* number control = datapoint key | bit 31 */
#define SC_MEASUREMENT 1
#define EC_CONFIG      1
#define NUMBER_MODE_BOX 1
#define NBTN           3
/* B20182 holds the controller's service (technician) password on boards that
   have it: still published, but disabled by default in Home Assistant */
#define KEY_SERVICE_PASSWORD DP_KEY('B', 20182)
#define NUMBER_MAX     999999.0f

/* entity index: 0..2 buttons, 3 LED brightness, then one sensor per datapoint,
   then one number per B datapoint */
#define IDX_LED     NBTN
#define IDX_SENSOR0 (NBTN + 1)
#define NUMBER_MODE_SLIDER 2
static uint8_t gLedPush;          /* brightness changed: push its state */
static int n_numbers(void){ int j, n = 0; for (j=0;j<(int)g_dp_count;j++) if (DP_LETTER(g_dp[j].key)=='B') n++; return n; }
static int nent(void) { return IDX_SENSOR0 + (int)g_dp_count + n_numbers(); }
/* datapoint index of the k-th B datapoint */
static int nth_number(int k){ int j; for (j=0;j<(int)g_dp_count;j++) if (DP_LETTER(g_dp[j].key)=='B' && k-- == 0) return j; return -1; }

/* ---- clients ---- */
#define NAPI    2
#define TX_ROOM 160             /* worst-case size of one queued message (= gScratch) */
typedef struct {
	SOCKET   s;
	uint8_t  used, subscribed, busy;
	uint8_t  closing;            /* close ourselves once the tx queue drained */
	int16_t  list_pos;           /* -1 idle, else next entity to list        */
	int16_t  state_pos;          /* -1 idle, else next entity for a full dump */
	uint16_t rxlen, txlen;
	uint32_t last;               /* ms of the last socket event (stale-slot reaper) */
	uint8_t  rx[256];
	uint8_t  tx[1024];           /* one WINC send(); larger sends get truncated */
} apicli_t;

/* Home Assistant pings every ~20 s, so 60 s without data means the client is
   gone: the recv timeout fires and we close. A slot without any event for
   longer lost its socket and is freed WITHOUT close() (see portal.c). */
#define API_RECV_TMO 60000u
#define API_STALE_MS 90000u

static apicli_t gCli[NAPI];
static SOCKET   gApi = -1;
static uint8_t  gMac[6];
static char     gMacStr[18];
static uint32_t gNow;           /* ms, updated by esphome_tick() */

/* ---- helpers ---- */
static apicli_t *cli_find(SOCKET s){ int i; for(i=0;i<NAPI;i++) if(gCli[i].used&&gCli[i].s==s) return &gCli[i]; return 0; }
static apicli_t *cli_alloc(SOCKET s){ int i; for(i=0;i<NAPI;i++) if(!gCli[i].used){ memset(&gCli[i],0,sizeof(gCli[i])); gCli[i].used=1; gCli[i].s=s; gCli[i].list_pos=-1; gCli[i].state_pos=-1; gCli[i].last=gNow; return &gCli[i]; } return 0; }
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
	send(c->s, c->tx, c->txlen, 0);
	c->txlen = 0;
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

static void send_list_idx(apicli_t *c, int idx){
	static const char *const btn_oid[NBTN]  = { "power_on", "power_off", "unblock" };
	static const char *const btn_name[NBTN] = { "Power on", "Power off", "Unblock" };
	static const char *const btn_icon[NBTN] = { "mdi:power", "mdi:power-off", "mdi:lock-open-variant" };
	pbuf p; pb_init(&p, gScratch, sizeof(gScratch));
	if (idx < NBTN) {                                 /* stove command buttons */
		int b = idx;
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
		pb_float(&p, 7, 100.0f);                      /* min 0 = default */
		pb_float(&p, 8, 1.0f);
		pb_varint_field(&p, 10, EC_CONFIG);
		pb_string(&p, 11, "%");
		pb_varint_field(&p, 12, NUMBER_MODE_SLIDER);
		enq(c, MT_LIST_NUMBER, gScratch, p.len);
	} else if (idx >= IDX_SENSOR0 + (int)g_dp_count) { /* parameter control (number) */
		char oid[16], name[16];
		int j = nth_number(idx - IDX_SENSOR0 - (int)g_dp_count);
		uint32_t key;
		if (j < 0) return;
		key = g_dp[j].key;
		dp_label(oid, key, 1); dp_label(name, key, 0);
		strcat(oid, "_set"); strcat(name, " set");
		pb_string(&p, 1, oid);
		pb_fixed32(&p, 2, key | KEY_NUMBER_BIT);
		pb_string(&p, 3, name);
		pb_string(&p, 5, "mdi:pencil");
		pb_float(&p, 7, NUMBER_MAX);                  /* min_value 0 = default */
		pb_float(&p, 8, 1.0f);
		pb_varint_field(&p, 9, 1);                    /* disabled_by_default */
		pb_varint_field(&p, 10, EC_CONFIG);
		pb_varint_field(&p, 12, NUMBER_MODE_BOX);
		enq(c, MT_LIST_NUMBER, gScratch, p.len);
	} else {                                          /* stove datapoint sensor */
		char oid[12], name[12];
		uint32_t key = g_dp[idx-IDX_SENSOR0].key;
		dp_label(oid, key, 1); dp_label(name, key, 0);
		pb_string(&p, 1, oid);
		pb_fixed32(&p, 2, key);
		pb_string(&p, 3, name);
		pb_varint_field(&p, 10, SC_MEASUREMENT);
		if (key == KEY_SERVICE_PASSWORD) pb_varint_field(&p, 12, 1);   /* disabled_by_default */
		enq(c, MT_LIST_SENSOR, gScratch, p.len);
	}
}

static void send_number_state(apicli_t *c, int j){
	pbuf p; dp_t *d = &g_dp[j];
	pb_init(&p, gScratch, sizeof(gScratch));
	pb_fixed32(&p, 1, d->key | KEY_NUMBER_BIT);
	if (d->valid) pb_opt_float(&p, 2, (float)d->val);
	else          pb_varint_field(&p, 3, 1);
	enq(c, MT_STATE_NUMBER, gScratch, p.len);
}

static void send_state_idx(apicli_t *c, int idx){
	pbuf p; pb_init(&p, gScratch, sizeof(gScratch));
	if (idx == IDX_LED) {
		pb_fixed32(&p, 1, KEY_LED_BRIGHTNESS);
		pb_opt_float(&p, 2, (float)led_brightness());
		enq(c, MT_STATE_NUMBER, gScratch, p.len);
		return;
	}
	if (idx < IDX_SENSOR0) return;                   /* buttons have no state */
	if (idx >= IDX_SENSOR0 + (int)g_dp_count) {      /* number control */
		int j = nth_number(idx - IDX_SENSOR0 - (int)g_dp_count);
		if (j >= 0) send_number_state(c, j);
		return;
	}
	{
		dp_t *d = &g_dp[idx-IDX_SENSOR0];
		pb_fixed32(&p, 1, d->key);
		if (d->valid) pb_opt_float(&p, 2, (float)d->val);
		else          pb_varint_field(&p, 3, 1);       /* missing_state: not received yet */
		enq(c, MT_STATE_SENSOR, gScratch, p.len);
	}
}

/* queue as much of a pending entity list / state dump as fits */
static void pump(apicli_t *c){
	while (c->list_pos >= 0 && room(c)) {
		if (c->list_pos < nent()) send_list_idx(c, c->list_pos++);
		else { enq(c, MT_LIST_DONE, gScratch, 0); c->list_pos = -1; }
	}
	while (c->list_pos < 0 && c->state_pos >= 0 && room(c)) {
		if (c->state_pos < nent()) send_state_idx(c, c->state_pos++);
		else c->state_pos = -1;
	}
}

/* key (field 1, fixed32) and float state (field 2) of a command request */
static void cmd_fields(const uint8_t *p, uint32_t n, uint32_t *key, float *val){
	uint32_t i = 0;
	*key = 0; *val = 0.0f;
	while (i < n) {
		uint8_t tag = p[i++];
		if ((tag & 7) == 5 && i + 4 <= n) {           /* 32-bit */
			uint32_t u = (uint32_t)p[i] | (uint32_t)p[i+1] << 8 | (uint32_t)p[i+2] << 16 | (uint32_t)p[i+3] << 24;
			if ((tag >> 3) == 1) *key = u;
			else if ((tag >> 3) == 2) { union { uint32_t u; float f; } x; x.u = u; *val = x.f; }
			i += 4;
		} else if ((tag & 7) == 0) {                   /* varint (device_id): skip */
			while (i < n && (p[i++] & 0x80)) { }
		} else return;
	}
}

static void handle_command(uint32_t type, const uint8_t *payload, uint32_t plen){
	uint32_t key; float v;
	cmd_fields(payload, plen, &key, &v);
	if (type == MT_BUTTON_CMD) {
		uint32_t id = key == KEY_BTN_ON ? STOVE_CMD_ON : key == KEY_BTN_OFF ? STOVE_CMD_OFF :
		              key == KEY_BTN_UNBLOCK ? STOVE_CMD_UNBLOCK : 0;
		if (id) { stove_link_write('J', id, 1); mb_log("esphome: stove command"); }
	} else if (key == KEY_LED_BRIGHTNESS) {
		if (v >= 0.0f && v <= 100.0f) led_set_brightness((uint8_t)(v + 0.5f));
		gLedPush = 1;                                 /* confirm (or snap back) in HA */
	} else if ((key & KEY_NUMBER_BIT) && DP_LETTER(key & ~KEY_NUMBER_BIT) == 'B') {
		int j = stove_find(key & ~KEY_NUMBER_BIT);
		if (j < 0) return;
		if (v >= 0.0f && v <= NUMBER_MAX && stove_link_write('B', DP_ID(g_dp[j].key), (uint32_t)(v + 0.5f)) == 0)
			mb_log("esphome: parameter write queued");
		else g_dp[j].dirty = 1;                       /* refused: control snaps back */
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
	case MT_SUBSCRIBE:   c->subscribed = 1; c->state_pos = 0; break;
	case MT_PING_REQ:    enq(c, MT_PING_RESP, gScratch, 0); break;
	case MT_BUTTON_CMD:
	case MT_NUMBER_CMD:  handle_command(type, payload, plen); break;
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
static void parse_frames(apicli_t *c){
	int off=0;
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
/* Home Assistant clients connected and subscribed (link LED) */
int esphome_clients(void){ int i, n = 0; for (i=0;i<NAPI;i++) if (gCli[i].used && gCli[i].subscribed) n++; return n; }

/* datapoints known (discovered or remembered) and no discovery running */
int esphome_ready(void){ return g_dp_count > 0 && g_link_state != LINK_SCAN; }

void esphome_start(void){
	struct sockaddr_in a;
	int i;
	for (i=0;i<NAPI;i++) gCli[i].used=0;
	m2m_wifi_get_mac_address(gMac);
	build_mac_str();
	memset(&a,0,sizeof(a));
	a.sin_family=AF_INET; a.sin_addr.s_addr=0; a.sin_port=_htons(6053);
	gApi = socket(AF_INET, SOCK_STREAM, 0);
	if (gApi >= 0) bind(gApi, (struct sockaddr*)&a, sizeof(a));
	mb_log("esphome: api up :6053");
}

int esphome_owns(int8_t sock){
	if (gApi>=0 && sock==gApi) return 1;
	return cli_find(sock) != 0;
}

void esphome_sock_cb(int8_t sock, uint8_t u8Msg, void *pvMsg){
	if (sock == gApi){
		switch (u8Msg){
		case SOCKET_MSG_BIND: { tstrSocketBindMsg *m=(tstrSocketBindMsg*)pvMsg;
			if (m && m->status==0) listen(gApi, 2); } break;
		case SOCKET_MSG_LISTEN: break;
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
				if (r && r->s16BufferSize == SOCK_ERR_TIMEOUT) close(c->s);
				cli_free(c);
				mb_log("esphome: client gone");
				break; }
			/* recv was issued into rx + (old rxlen); new bytes land at rx[rxlen] */
			c->rxlen += (uint16_t)r->s16BufferSize;
			parse_frames(c);
			if (c->rxlen < sizeof(c->rx))
				recv(c->s, c->rx + c->rxlen, (uint16)(sizeof(c->rx) - c->rxlen), API_RECV_TMO);
			else { close(c->s); cli_free(c); }   /* oversized frame: drop connection */
			} break;
		case SOCKET_MSG_SEND:
			c->busy = 0;
			pump(c);                            /* continue a paced list/state dump */
			flush(c);
			if (c->closing && !c->busy && c->txlen == 0) { close(c->s); cli_free(c); }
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
	for (i=0;i<NAPI;i++)
		if (gCli[i].used && ms - gCli[i].last > API_STALE_MS) { gCli[i].used = 0; mb_log("esphome: reaped stale slot"); }
	if (g_dp_set_changed) {
		g_dp_set_changed = 0;
		for (i=0;i<NAPI;i++) if (gCli[i].used) { close(gCli[i].s); cli_free(&gCli[i]); }
		mb_log("esphome: entity set changed, clients dropped");
		return;
	}
	if (ms - gLast < 2000) return;      /* every 2 s */
	gLast = ms;
	if (ms - gLastFull >= 60000) {      /* periodic full refresh (self-healing) */
		gLastFull = ms;
		for (i=0;i<NAPI;i++) if (gCli[i].used && gCli[i].subscribed && gCli[i].state_pos < 0) gCli[i].state_pos = 0;
	}
	for (i=0;i<NAPI;i++){
		apicli_t *c=&gCli[i];
		if (!c->used || !c->subscribed) continue;
		if (gLedPush && c->list_pos < 0 && room(c)) send_state_idx(c, IDX_LED);
		if (c->list_pos < 0 && c->state_pos < 0)
			for (j=0;j<(int)g_dp_count && room(c);j++) if (g_dp[j].dirty) {
				send_state_idx(c, IDX_SENSOR0 + j);
				if (DP_LETTER(g_dp[j].key) == 'B' && room(c)) send_number_state(c, j);
			}
		pump(c);
		flush(c);
	}
	for (j=0;j<(int)g_dp_count;j++) g_dp[j].dirty = 0;
	gLedPush = 0;
}
