/* Captive portal + status server for the SAMW25 custom firmware.
   AP mode : DNS catch-all (all names -> our IP) + HTTP Wi-Fi setup form.
   STA mode: HTTP status page (+ OTA upload, wired in ota.c).            */
#include <string.h>
#include "socket/include/socket.h"
#include "driver/include/m2m_types.h"
#include "portal.h"
#include "esphome_api.h"
#include "netlist.h"
#include "cfg.h"
#include "stove.h"
#include "stove_link.h"
#include "dbg.h"
#include "winc_socket.h"
#include "otapw.h"
#include "auth.h"
#include "apikey.h"
#include "pages.h"          /* every page, gzip: made by tools/mkpages.py from app/www */
#include "probe.h"
#include "textlog.h"
#include "scanlog.h"
#include "pagebuf.h"
#include "wifi_join.h"
#include "wifilog.h"
#include "dpname.h"
#include "dpinfo.h"
#include "srvcheck.h"
#include "wififind.h"

extern void reboot(void);
/* set to request a live rescan (handled in main's loop); AP is dropped+rebuilt */
extern volatile uint8_t g_rescan;
/* Save creds parsed from the setup form (ssid/psk); sec: 1=open,2=wpa. */
extern void app_save_creds(const char *ssid, const char *psk, uint8_t sec);
/* OTA hooks (ota.c): stream POST /ota body to staging flash.               */
extern void ota_begin(uint32_t total);
extern void ota_feed(const uint8_t *data, uint32_t n);
extern int  ota_finalize(void);
extern const char *ota_slots(void);

#define NCLI 3
enum { LIST_DP, LIST_SCAN, LIST_WLOG, LIST_PROBE, LIST_SNIFF };
typedef struct {
	SOCKET  s;
	uint16_t session;          /* driver session id at accept (ids get reused) */
	uint8_t used;
	uint8_t sending;
	uint8_t watch;             /* a recv() is open while we send, see tx_start_p() */
	uint8_t reboot_after;
	uint8_t rescan_after;
	uint8_t mode;              /* 0 = normal HTTP, 1 = OTA streaming, 2 = refused OTA (body ignored) */
	const char *deny;          /* mode 2: the response */
	uint16_t blen;
	int      txtotal, txsent;  /* chunked response send */
	const char *txp;           /* what is being sent: buf or a constant page */
	int32_t  list;             /* streamed text: next entry to send, -1 = none */
	uint8_t  lkind;            /* which: LIST_* */
	uint8_t  lhead;            /* 1 = header lines still to send */
	uint32_t ip;               /* address of the browser (lockout after wrong passwords) */
	uint8_t  auth;             /* AUTH_* of this request */
	uint32_t ota_total;
	uint32_t ota_written;
	uint32_t last;             /* ms of the last socket event (stale-slot reaper) */
	uint32_t txat;             /* ms of the last send() */
	char    buf[2048];
} cli_t;

/* A live client socket always gets an event within the WINC recv timeout
   (20 s); a slot silent for longer lost its socket. It is closed only if the
   driver still has it open with our session id: the id may be someone else's. */
#define CLI_STALE_MS 25000u

#define CLI_SEND_TMO 2000u     /* no SEND event by then: carry on without it */
#define TX_CHUNK 1024          /* max bytes per WINC send() (safe margin) */
/* bytes kept free at the end of the setup page so the form tail
   (</select> + SSID/password inputs + button + links) is ALWAYS emitted,
   even after the last network option overshoots the loop guard. */

static cli_t  gCli[NCLI];
static SOCKET gDns  = -1;
static SOCKET gHttp = -1;
static int8_t gHttpOk;     /* 1 = listening, 0 = not yet, -1 = failed */
static uint8_t gAp;
#define WEB_WINDOW_MS 300000u   /* web interface open after a reset, see web_blocked() */
static uint8_t gWebWindowOver;  /* latched: g_ms wraps after 49 days */
static uint8_t gRun;            /* between portal_start() and portal_stop() */
static uint8_t gWebShut;        /* port 80 closed on purpose: web interface off in HA */
static uint8_t gIp[4];
static uint8_t gDnsBuf[512];
static uint8_t gDnsResp[512];
static uint8_t gDrain[16];      /* received while sending: ignored */
static uint32_t gNow;           /* ms, updated by portal_tick() */

/* ---------- small helpers ---------- */
static cli_t *cli_find(SOCKET s){ int i; for(i=0;i<NCLI;i++) if(gCli[i].used&&gCli[i].s==s) return &gCli[i]; return 0; }
static cli_t *cli_alloc(SOCKET s){ int i; for(i=0;i<NCLI;i++) if(!gCli[i].used){ gCli[i].used=1;gCli[i].list=-1;gCli[i].lkind=LIST_DP;gCli[i].lhead=0;gCli[i].s=s;gCli[i].session=sock_session(s);gCli[i].blen=0;gCli[i].sending=0;gCli[i].watch=0;gCli[i].reboot_after=0;gCli[i].rescan_after=0;gCli[i].mode=0;gCli[i].txtotal=0;gCli[i].txsent=0;gCli[i].ota_total=0;gCli[i].ota_written=0;gCli[i].last=gNow; return &gCli[i];} return 0; }

void portal_forget_sock(int8_t sock){ int i; for(i=0;i<NCLI;i++) if(gCli[i].used&&gCli[i].s==sock) gCli[i].used=0; }

static void tx_done(cli_t *c, int ok);
static void web_switch(void);
void portal_tick(uint32_t ms){
	int i;
	gNow = ms;
	if (ms >= WEB_WINDOW_MS) gWebWindowOver = 1;
	web_switch();
	for (i=0;i<NCLI;i++) if (gCli[i].used && gCli[i].sending && ms - gCli[i].txat > CLI_SEND_TMO) tx_done(&gCli[i], 0);
	for (i=0;i<NCLI;i++)
		if (gCli[i].used && ms - gCli[i].last > CLI_STALE_MS) {
			gCli[i].used = 0;
			mb_log(sock_close_session(gCli[i].s, gCli[i].session) ? "portal: closed stale socket" : "portal: reaped stale slot");
		}
}

/* Start/continue sending in TX_CHUNK pieces. A recv() stays open meanwhile: if
   the client goes away, the WINC reports it to an open recv(). Without one it
   hands the socket id to the next connection, reports the abort to that one and
   may even send it the piece still in flight. */
static void tx_next(cli_t *c){
	int n = c->txtotal - c->txsent;
	if (n > TX_CHUNK) n = TX_CHUNK;
	c->txat = gNow;
	if (send(c->s, (void *)(c->txp + c->txsent), (uint16)n, 0) == SOCK_ERR_NO_ERROR) c->txsent += n;   /* else again after CLI_SEND_TMO */
}
static void tx_start_p(cli_t *c, const char *p, int n){
	c->sending=1; c->txtotal=n; c->txsent=0; c->txp=p;
	if (!c->watch) { c->watch=1; recv(c->s, gDrain, sizeof(gDrain), 20000); }
	tx_next(c);
}
static void tx_start(cli_t *c, int n){ tx_start_p(c, c->buf, n); }
static void cli_free(cli_t *c){ c->used=0; }

/* Case-insensitive ASCII "not equal" over n bytes (1 = differ, 0 = equal) —
   the only case-folding in the image, so strncasecmp and the ctype table it
   pulls in (337 B) are not worth it.  The names are literals without NULs and
   the caller keeps every compared byte in bounds, so stopping at the first
   difference decides exactly what strncasecmp's zero/nonzero result would. */
static int ci_ne(const char *a, const char *b, int n)
{
	for (; n; a++, b++, n--) {
		char x = *a, y = *b;
		if (x >= 'A' && x <= 'Z') x += ' ';
		if (y >= 'A' && y <= 'Z') y += ' ';
		if (x != y) return 1;
	}
	return 0;
}

/* Value of a request header in b[0..n) (trimmed); returns its length, 0 if absent. */
static int hdr_str(const char *b, int n, const char *name, const char **val)
{
	int nl = (int)strlen(name), i, e;
	*val = b;
	for (i = 1; i + nl < n; i++) {
		if (b[i-1] != '\n' || b[i+nl] != ':' || ci_ne(b+i, name, nl)) continue;
		i += nl + 1;
		while (i < n && b[i] == ' ') i++;
		for (e = i; e < n && b[e] != '\r' && b[e] != '\n'; e++) { }
		while (e > i && b[e-1] == ' ') e--;
		*val = b + i;
		return e - i;
	}
	return 0;
}

/* A short plain-text answer: "status\ntext"; resp_put() writes it with the headers. */
#define RESP(status, text) status "\n" text
static int resp_put(char *b, int max, const char *r)
{
	static const char H1[] = "HTTP/1.0 ", H2[] = "\r\nContent-Type:text/plain\r\nConnection:close\r\n\r\n";
	const char *t = r;
	int k, n = sizeof(H1) - 1;
	while (*t != '\n') t++;
	k = (int)strlen(t + 1);
	if (n + (t - r) + (int)sizeof(H2) + k > max) return 0;
	memcpy(b, H1, n);
	memcpy(b + n, r, t - r); n += t - r;
	memcpy(b + n, H2, sizeof(H2) - 1); n += sizeof(H2) - 1;
	memcpy(b + n, t + 1, k);
	return n + k;
}

int portal_ota_busy(void){ int i; for(i=0;i<NCLI;i++) if(gCli[i].used && gCli[i].mode==1) return 1; return 0; }

/* Who sends this request: a session cookie, else the password header (scripts;
   wrong ones count towards the lockout). Sets and returns c->auth (AUTH_*). */
static int auth_of(cli_t *c, int he, int header)
{
	const char *v;
	int n = hdr_str(c->buf, he, "Cookie", &v), k;
	c->auth = AUTH_NONE;
	if (n > 0 && (k = auth_session(v, n)) != AUTH_NONE) return c->auth = (uint8_t)k;
	if (!header) return AUTH_NONE;
	n = hdr_str(c->buf, he, "X-OTA-Password", &v);
	if (n > 0 && (k = auth_password(c->ip, v, n)) > 0) c->auth = (uint8_t)k;
	return c->auth;
}

/* May this client upload now? 0 = yes, else the refusal to send. */
/* the Web interface switch in HA is off and HA is paired: everything here is
   refused, only the ESPHome API stays. Not in the first 5 min after a reset
   (the way back in) and not in setup mode. */
#define WEB_OFF RESP("403 Forbidden", "The web interface is turned off in Home Assistant (switch Web interface). " \
                "Reset the module once: it is open for 5 minutes after that.")
static int web_blocked(void){ return !gAp && gWebWindowOver && web_off() && web_paired(); }

static const char *ota_refusal(const cli_t *c, int he){
	const char *pw; int i, n;
	(void)pw; (void)n;
	if (web_blocked()) return WEB_OFF;
	if (auth_of((cli_t *)c, he, 1) != AUTH_OK) return RESP("401 Unauthorized", "Refused: log in first (or wrong password)");
	for (i=0;i<NCLI;i++)
		if (&gCli[i] != c && gCli[i].used && gCli[i].mode == 1)
			return RESP("409 Conflict", "Refused: another upload is running");
	return 0;
}

/* whole OTA body received: check + stage it, tell the client */
static void ota_reply(cli_t *c){
	static const char OK[]="HTTP/1.0 200 OK\r\nConnection:close\r\n\r\nOTA OK, rebooting. Reconnect in ~15 s.";
	static const char BAD[]="HTTP/1.0 400 Bad Request\r\nConnection:close\r\n\r\nRejected: file damaged, or not an app image for this module (build with ./build.sh)";
	int n;
	if (c->mode == 2) {
		n = resp_put(c->buf, sizeof(c->buf), c->deny); c->sending=1; c->txat=gNow;
		send(c->s, c->buf, (uint16)n, 0);
		return;
	}
	c->reboot_after = ota_finalize();
	n = c->reboot_after ? sizeof(OK)-1 : sizeof(BAD)-1;
	memcpy(c->buf, c->reboot_after ? OK : BAD, n); c->sending=1; c->txat=gNow;
	send(c->s, c->buf, (uint16)n, 0);
}

static int find_hdr_end(const char *b, int n)
{
	int i;
	for (i = 0; i + 3 < n; i++)
		if (b[i]=='\r'&&b[i+1]=='\n'&&b[i+2]=='\r'&&b[i+3]=='\n') return i+4;
	return -1;
}

static int hdr_int(const char *b, int n, const char *name)
{
	int nl = (int)strlen(name), i, v;
	for (i = 0; i + nl < n; i++) {
		if (!ci_ne(b+i, name, nl)) {
			i += nl; while (i<n && (b[i]==' '||b[i]==':')) i++;
			v = 0; while (i<n && b[i]>='0'&&b[i]<='9'){ v=v*10+(b[i]-'0'); i++; }
			return v;
		}
	}
	return -1;
}

static int url_decode(char *dst, const char *src, int srclen, int dstmax)
{
	int i=0,o=0;
	while (i<srclen && o<dstmax-1) {
		char c=src[i];
		if (c=='+'){ dst[o++]=' '; i++; }
		else if (c=='%'&&i+2<srclen){
			int hi=src[i+1],lo=src[i+2];
			hi=(hi>='a')?hi-'a'+10:(hi>='A')?hi-'A'+10:hi-'0';
			lo=(lo>='a')?lo-'a'+10:(lo>='A')?lo-'A'+10:lo-'0';
			dst[o++]=(char)((hi<<4)|lo); i+=3;
		} else { dst[o++]=c; i++; }
	}
	dst[o]=0; return o;
}

/* find value of form field "key=" in body [p,end); writes decoded to out. */
static int form_field(const char *body, int blen, const char *key, char *out, int outmax)
{
	int kl=(int)strlen(key), i;
	out[0]=0;
	for (i=0;i<blen;i++){
		if ((i==0 || body[i-1]=='&') && i+kl<blen && !strncmp(body+i,key,kl) && body[i+kl]=='='){
			int vs=i+kl+1, ve=vs; while(ve<blen&&body[ve]!='&') ve++;
			return url_decode(out, body+vs, ve-vs, outmax);
		}
	}
	return 0;
}

/* ---------- HTTP responses ---------- */
#define HDR_HTML_S \
	"HTTP/1.0 200 OK\r\nContent-Type:text/html;charset=utf-8\r\nConnection:close\r\n\r\n"

/* shared <head> + CSS (compact) */
#define HEAD_S \
	"<!doctype html><meta name=viewport content='width=device-width,initial-scale=1'>" \
	"<title>4Heat</title><style>" \
	"body{font-family:system-ui,Segoe UI,Roboto,sans-serif;max-width:430px;margin:22px auto;padding:0 16px;color:#222}" \
	"h2{color:#c0392b;margin:.2em 0}label{font-size:13px;color:#666}" \
	"select,input,button{width:100%;padding:9px;margin:5px 0;box-sizing:border-box;font-size:16px;border:1px solid #ccc;border-radius:7px}" \
	"button{background:#c0392b;color:#fff;border:0;font-weight:600}a{color:#c0392b}" \
	"</style>"

/* What a page request gets: a loader that fetches the bundle of all pages
   (/ui.txt, see tools/mkpages.py; the browser caches it) and shows the page
   named between the two parts; if the bundle does not come, it tries again. */
#define UI_LOADER_A HDR_HTML_S "<!doctype html><meta name=viewport content='width=device-width,initial-scale=1'><title>4Heat</title>" \
	"<script>fetch('/ui.txt?v=" UI_VER "').then(r=>r.text()).then(t=>{t=t.split('\\0');document.open();document.write(t[0]+t[t.indexOf('"
#define UI_LOADER_B "')+1]);document.close()}).catch(()=>setTimeout(()=>location.reload(),2000))</script>"   /* busy module: try again */

/* header of every text list (/x.txt) */
static const char HDR_TXT[] = "HTTP/1.0 200 OK\r\nContent-Type:text/plain;charset=utf-8\r\nCache-Control:no-store\r\nConnection:close\r\n\r\n";

/* append helpers (bounded) */
static int sapp(char *b, int n, int max, const char *s){
	int l=(int)strlen(s); if (n+l < max){ memcpy(b+n,s,l); n+=l; } return n;
}
static void tx_page(cli_t *c, const char *name){
	int n = sapp(c->buf, 0, sizeof(c->buf), UI_LOADER_A);
	n = sapp(c->buf, n, sizeof(c->buf), name);
	tx_start(c, sapp(c->buf, n, sizeof(c->buf), UI_LOADER_B));
}
static int uapp(char *b, int n, int max, uint32_t v){
	char t[10]; int k = 0;
	do { t[k++] = (char)('0' + v % 10u); v /= 10u; } while (v);
	while (k && n < max - 1) b[n++] = t[--k];
	return n;
}
static int iapp(char *b, int n, int max, int v){
	char t[12]; int k=0, neg=v<0;
	uint32_t u = neg ? 0u-(uint32_t)v : (uint32_t)v, q;
	do {            /* u/10 without a division: the M0+ has none, and long lists print thousands of numbers */
		q = (u>>1) + (u>>2); q += q>>4; q += q>>8; q += q>>16; q >>= 3;
		u -= q*10u;
		if (u > 9u) { u -= 10u; q++; }
		t[k++]=(char)('0'+u); u=q;
	} while (u);
	if (neg && n<max) b[n++]='-';
	while (k && n<max) b[n++]=t[--k];
	return n;
}

static int macapp(char *b, int n, int max, const uint8_t *m)
{
	static const char h[] = "0123456789abcdef";
	char t[18]; int i;
	for (i=0;i<6;i++) { t[i*3]=h[m[i]>>4]; t[i*3+1]=h[m[i]&15]; t[i*3+2]= i<5 ? ':' : 0; }
	return sapp(b,n,max,t);
}







/* identification text without leading zeros; only harmless characters */
static int info_app(char *b, int n, int max, int i)
{
	const char *t = stove_link_info(i);
	if (!*t) return sapp(b,n,max,"?");
	if (!stove_link_info_unconfirmed(i)) while (*t == '0' && t[1]) t++;   /* 0102 stays 0102 */
	for (; *t && n < max-1; t++)
		b[n++] = (*t>='0'&&*t<='9')||(*t>='A'&&*t<='Z')||(*t>='a'&&*t<='z')||*t=='.'||*t=='-'||*t=='/'||*t==':' ? *t : '_';
	b[n] = 0;
	return n;
}


static const char *const k_infos[BOARD_INFOS] = { "product", "version", "revision", "firmware", "date" };

/* /status.txt for the status page (www/status.html): key=value per line */
static int kv(char *b, int n, int max, const char *k, int v) { n=sapp(b,n,max,k); b[n++]='='; n=iapp(b,n,max,v); b[n++]='\n'; return n; }
static int page_status_txt(char *b, int max)
{
	int n=0, i;
	n=sapp(b,n,max,HDR_TXT);
	n=kv(b,n,max,"pw",otapw_is_set()); n=kv(b,n,max,"enc",apikey_get() != 0); n=kv(b,n,max,"weboff",web_off() && web_paired());
	n=sapp(b,n,max,"ip="); for (i=0;i<4;i++){ n=iapp(b,n,max,gIp[i]); if(i<3) b[n++]='.'; } b[n++]='\n';
	n=kv(b,n,max,"scan",g_link_state == LINK_SCAN || stove_link_scan_paused());
	n=kv(b,n,max,"pct",(int)((uint32_t)g_disc_done * 100u / (g_disc_total ? g_disc_total : 1)));
	n=kv(b,n,max,"hits",(int)g_disc_hits); n=kv(b,n,max,"wait",stove_link_scan_paused() || !scanlog_room());
	n=kv(b,n,max,"present",g_link_present); n=kv(b,n,max,"dps",(int)g_dp_count);
	if (*stove_link_info(0)) {
		n=kv(b,n,max,"clima",stove_link_board() == BOARD_CLIMA600);
		for (i=0;i<BOARD_INFOS;i++) {
			n=sapp(b,n,max,"info"); b[n++]=(char)('0'+i); b[n++]='=';
			if (*stove_link_info(i)) n=info_app(b,n,max,i);
			b[n++]='\n'; n=sapp(b,n,max,"u"); b[n++]=(char)('0'+i); b[n++]='='; b[n++]=(char)('0'+(stove_link_info_unconfirmed(i)!=0)); b[n++]='\n';
		}
	}
	n=kv(b,n,max,"ha",esphome_clients()); n=kv(b,n,max,"haready",esphome_ready());
#ifndef NO_RESEARCH
	n=kv(b,n,max,"research",1);
#endif
	return n;
}

/* plain-text link diagnostics: state line, then "Lnnnnn=value" per datapoint */
static int page_stove_txt(char *b, int max)
{
	static const char *const st[] = { "wait", "ident", "scan", "poll", "watch", "probe", "listen" };
	int n=0, i;
	n=sapp(b,n,max,"HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\nConnection:close\r\n\r\nstate=");
	n=sapp(b,n,max,st[g_link_state <= LINK_SNIFF ? g_link_state : 0]);
	n=sapp(b,n,max," present="); n=iapp(b,n,max,g_link_present);
	n=sapp(b,n,max," dps=");     n=iapp(b,n,max,(int)g_dp_count);
	n=sapp(b,n,max," ident=");   n=iapp(b,n,max,(int)(stove_ident() & 0x7FFFFFFFu));
	n=sapp(b,n,max," scan=");    n=iapp(b,n,max,(int)g_disc_done);
	n=sapp(b,n,max,"/");         n=iapp(b,n,max,(int)g_disc_total);
	n=sapp(b,n,max," hits=");    n=iapp(b,n,max,(int)g_disc_hits);
	n=sapp(b,n,max," trunc=");   n=iapp(b,n,max,g_disc_truncated);
	n=sapp(b,n,max," tx=");      n=iapp(b,n,max,(int)g_link_tx_frames);
	n=sapp(b,n,max," rx=");      n=iapp(b,n,max,(int)g_link_rx_frames);
	n=sapp(b,n,max," wr_ok=");   n=iapp(b,n,max,(int)g_link_writes_ok);
	n=sapp(b,n,max," wr_fail="); n=iapp(b,n,max,(int)g_link_writes_failed);
	n=sapp(b,n,max," ha="); n=iapp(b,n,max,esphome_clients());
	n=sapp(b,n,max," readonly="); n=iapp(b,n,max,stove_link_readonly()); n=sapp(b,n,max,ota_slots());
	for (i=0;i<BOARD_INFOS;i++) { n=sapp(b,n,max," "); n=sapp(b,n,max,k_infos[i]); n=sapp(b,n,max,"="); n=info_app(b,n,max,i); }
	n=sapp(b,n,max,"\n");
	for (i=0; i<(int)g_dp_count && n < max-24; i++) {
		char id[8];
		uint32_t x = DP_ID(g_dp[i].key); int k;
		id[0] = DP_LETTER(g_dp[i].key);
		for (k=5;k>=1;k--){ id[k]=(char)('0'+x%10u); x/=10u; }
		id[6]='='; id[7]=0;
		n=sapp(b,n,max,id);
		if (g_dp[i].valid) n=iapp(b,n,max,(int)g_dp[i].val); else n=sapp(b,n,max,"?");
		n=sapp(b,n,max,"\n");
	}
	return n;
}

/* One line per answer of the last discovery: "id;raw;name;readable value;flags",
   A bitwise datapoint is followed by "J30016.0;1;name;on;b" for each bit
   ("eb": this bit is offered to ESPHome; the e of J30016 itself means the byte).
   ";min;max;divisor" follow if known: range of a setting (raw), decimals.
   flags: e = offered to ESPHome, n = named by the user, =J30070 = repeats that one.
   Sent in pieces of one buffer each (c->list = next entry). First line:
   "#discovery running;IDs asked;of;user's selection;max. selection;entries". */
#ifndef NO_RESEARCH
/* /probe.txt?from=seq and /sniff.txt?from=seq: what is in the page buffer
   (pagebuf.h) from seq on; the request frees all before seq. The page keeps it.
   Both start "#gen;first seq here;next seq;complete;" (gen 0: the buffer holds
   something else), then
   probe: "running;IDs asked;of;letters;range", per entry
          "seq;letter;first ID;last ID;answers;frame as text;frame in hex";
   listen: "listening;bytes;baud;seconds left;bytes lost", per burst
          "seq;ms since the start;bytes in hex;as text;errors". */
static int pb_head(char *b, int n, int max, uint8_t kind)
{
	int k = pagebuf_kind() == kind;
	n=sapp(b,n,max,HDR_TXT); n=sapp(b,n,max,"#");
	n=uapp(b,n,max,k ? pagebuf_gen() : 0u); b[n++]=';';
	n=iapp(b,n,max,k ? (int)pagebuf_first() : 0); b[n++]=';';
	n=iapp(b,n,max,k ? (int)pagebuf_next() : 0); b[n++]=';';
	n=iapp(b,n,max,k && pagebuf_done()); b[n++]=';';
	return n;
}

static int probe_fill(cli_t *c, char *b, int max)
{
	static const char hx[] = "0123456789ABCDEF";
	int n = 0, k;
	probeent_t e;
	if (c->lhead) {
		c->lhead = 0;
		n=pb_head(b,n,max,PB_PROBE);
		n=iapp(b,n,max,g_probe_on); b[n++]=';';
		n=iapp(b,n,max,(int)g_probe_done); b[n++]=';';
		n=iapp(b,n,max,(int)g_probe_total); b[n++]=';';
		n=sapp(b,n,max,g_probe_letters); b[n++]=';';
		if (g_probe_to != PROBE_PATTERN) { n=iapp(b,n,max,(int)g_probe_from); b[n++]='-'; n=iapp(b,n,max,(int)g_probe_to); }
		b[n++]='\n';
	}
	for (; n < max - 100 && probe_entry((uint32_t)c->list, &e); c->list++) {
		uint32_t v[2]; int j;
		v[0] = e.id; v[1] = e.last;
		n=iapp(b,n,max,(int)c->list); b[n++]=';'; b[n++]=(char)e.q; b[n++]=';';
		for (j = 0; j < 2; j++) { uint32_t x = v[j]; for (k = 4; k >= 0; k--) { b[n+k] = (char)('0' + x % 10u); x /= 10u; } n += 5; b[n++]=';'; }
		n=iapp(b,n,max,e.n); b[n++]=';';
		for (k = 0; k < 18; k++) { char ch = e.raw[k]; b[n++] = (ch >= ' ' && ch < 0x7F && ch != ';') ? ch : '?'; }
		b[n++]=';';
		for (k = 0; k < 18; k++) { b[n++] = hx[(uint8_t)e.raw[k] >> 4]; b[n++] = hx[e.raw[k] & 15]; }
		b[n++] = '\n';
	}
	if (!probe_entry((uint32_t)c->list, &e)) c->list = -1;
	if (!n) b[n++] = '\n';
	return n;
}

static int sniff_fill(cli_t *c, char *b, int max)
{
	static const char hx[] = "0123456789ABCDEF";
	int n = 0, k;
	sniffent_t e;
	if (c->lhead) {
		c->lhead = 0;
		n=pb_head(b,n,max,PB_SNIFF);
		n=iapp(b,n,max,g_sniff_on); b[n++]=';';
		n=iapp(b,n,max,(int)g_sniff_bytes); b[n++]=';';
		n=iapp(b,n,max,(int)g_sniff_baud); b[n++]=';';
		n=iapp(b,n,max,(int)stove_link_sniff_left()); b[n++]=';';
		n=iapp(b,n,max,(int)g_sniff_lost); b[n++]='\n';
	}
	for (; n < max - 160 && sniff_entry((uint32_t)c->list, &e); c->list++) {
		n=iapp(b,n,max,(int)c->list); b[n++]=';';
		n=iapp(b,n,max,(int)e.ms); b[n++]=';';
		for (k = 0; k < e.n; k++) { b[n++] = hx[e.c[k] >> 4]; b[n++] = hx[e.c[k] & 15]; }
		b[n++]=';';
		for (k = 0; k < e.n; k++) b[n++] = (e.c[k] >= ' ' && e.c[k] < 0x7F && e.c[k] != ';') ? (char)e.c[k] : '.';
		b[n++]=';';
		if (e.f & 1u) n=sapp(b,n,max,"parity ");
		if (e.f & 2u) n=sapp(b,n,max,"framing ");
		if (e.f & 4u) n=sapp(b,n,max,"overflow ");
		if (e.f & SN_LOST) n=sapp(b,n,max,"lost before ");
		b[n++]='\n';
	}
	if (!sniff_entry((uint32_t)c->list, &e)) c->list = -1;
	if (!n) b[n++] = '\n';
	return n;
}

#endif
/* one datapoint: "ID;raw;name;shown;flags;lo;hi;div;unit;interval", flags e = in
   the ESPHome set, n/u/l/i = own name/unit/limits/update interval (s), w =
   bitwise; then, if bitwise, 8 rows for its bits. num = 0:
   raw is the answer as text (or none). */
static int dp_row(char *b, int n, int max, uint32_t key, int num, int32_t v, const char *raw)
{
	const dpinfo_t *d = dpinfo_find(key);
	const char *own = dpname_get(key), *ou = dpname_unit(key), *unit = ou ? ou : d ? d->unit : 0, *txt = 0;
	int32_t lo, hi;
	int k, dp = stove_find(key), ol = dpname_lim(key, &lo, &hi), bw = stove_bitwise(key), tb = d && (d->flags & DPF_BITS);
	uint32_t iv = dp >= 0 ? dpname_iv(key) : 0;
	int rg = ol || (DP_LETTER(key) == 'B' && dp_range(key, &lo, &hi)), dv = !d ? 0 : d->flags & DPF_CENTI ? 100 : d->flags & DPF_DECI ? 10 : 0;
	b[n++] = DP_LETTER(key); n=iapp(b,n,max,(int)DP_ID(key)); b[n++]=';';
	if (num) n=iapp(b,n,max,(int)v);
	else if (raw) for (k=0;k<12;k++) { char ch=raw[k]; b[n++] = (ch>' ' && ch<0x7F && ch!=';') ? ch : '?'; }
	b[n++]=';';
	if (own) n=sapp(b,n,max,own); else if (d) n=sapp(b,n,max,d->name);
	b[n++]=';';
	if (num) {
		if (d && d->opts) txt = dpinfo_text(d, (uint32_t)v);
		if (txt) n=sapp(b,n,max,txt);
		else if (d && !tb) {
			uint32_t a = v < 0 ? 0u-(uint32_t)v : (uint32_t)v;
			if (v < 0) b[n++]='-';
			if (dv == 100) { n=iapp(b,n,max,(int)(a/100u)); b[n++]='.'; b[n++]=(char)('0'+a/10u%10u); b[n++]=(char)('0'+a%10u); }
			else if (dv == 10) { n=iapp(b,n,max,(int)(a/10u)); b[n++]='.'; b[n++]=(char)('0'+a%10u); }
			else n=iapp(b,n,max,(int)a);
			if (unit) { b[n++]=' '; n=sapp(b,n,max,unit); }
		} else if (ou) { n=iapp(b,n,max,(int)v); b[n++]=' '; n=sapp(b,n,max,ou); }
	}
	b[n++]=';';
	if (dp >= 0 && (!bw || stove_bit_on(dp, STOVE_BYTE))) b[n++]='e';
	if (own) b[n++]='n';
	if (ou) b[n++]='u';
	if (ol) b[n++]='l';
	if (iv) b[n++]='i';
	if (bw) b[n++]='w';
	b[n++]=';'; if (rg) n=iapp(b,n,max,(int)lo);
	b[n++]=';'; if (rg) n=iapp(b,n,max,(int)hi);
	b[n++]=';'; if (dv) n=iapp(b,n,max,dv);
	b[n++]=';'; if (unit) n=sapp(b,n,max,unit);
	if (iv) { b[n++]=';'; n=iapp(b,n,max,(int)iv); }
	b[n++]='\n';
	if (bw) for (k=0;k<8;k++) {   /* also before the first value: the page shows what is chosen */
		b[n++] = DP_LETTER(key); n=iapp(b,n,max,(int)DP_ID(key));
		b[n++]='.'; b[n++]=(char)('0'+k); b[n++]=';'; if (num) b[n++]=(char)('0'+((uint32_t)v>>k&1u)); b[n++]=';';
		{ const char *ob = dpname_get(DP_BITKEY(key, k));
		  if (ob) n=sapp(b,n,max,ob); else if (tb && d->opts) n=sapp(b,n,max,d->opts[k].text); else { n=sapp(b,n,max,"Bit "); b[n++]=(char)('0'+k); }
		  n=sapp(b,n,max, !num ? ";;" : (uint32_t)v>>k&1u ? ";on;" : ";off;"); if (dp >= 0 && stove_bit_on(dp, k)) b[n++]='e'; b[n++]='b'; if (ob) b[n++]='n'; b[n++]='\n'; }
	}
	return n;
}

/* LIST_DP (/datapoints.txt): the ESPHome set with its live values, then the
   text answers of the identity letters. LIST_SCAN (/scan.txt?from=seq): the
   discovery's answers from seq on (scanlog.h), for the page to keep. */
#ifndef NO_RESEARCH
/* "?from=seq" after the path (at o): frees what is before, the list starts there */
static void pb_from(cli_t *c, int o, uint8_t lkind, uint8_t kind)
{
	const char *p = c->buf + o;
	uint32_t f = 0;
	if (!strncmp(p, "?from=", 6)) for (p += 6; *p >= '0' && *p <= '9' && f < 10000000u; p++) f = f * 10u + (uint32_t)(*p - '0');
	pagebuf_ack(kind, f, gNow);
	if (pagebuf_kind() == kind && f < pagebuf_first()) f = pagebuf_first();
	c->list = (int32_t)f; c->lkind = lkind; c->lhead = 1;
}
#endif
static int list_fill(cli_t *c)
{
	char *b = c->buf;
	int max = sizeof(c->buf), n = 0;
	uint32_t cnt = g_dp_count, tn = textlog_count();
	if (c->lkind == LIST_WLOG) return wifilog_fill(b, max, &c->list);
#ifndef NO_RESEARCH
	if (c->lkind == LIST_PROBE) return probe_fill(c, b, max);
	if (c->lkind == LIST_SNIFF) return sniff_fill(c, b, max);
#endif
	if (c->lhead) {
		c->lhead = 0;
		n=sapp(b,n,max,HDR_TXT); n=sapp(b,n,max,"#");
		if (c->lkind == LIST_SCAN) {
			n=uapp(b,n,max,scanlog_gen()); b[n++]=';';
			n=iapp(b,n,max,(int)scanlog_first()); b[n++]=';';
			n=iapp(b,n,max,(int)scanlog_next()); b[n++]=';';
			n=iapp(b,n,max,scanlog_done()); b[n++]='\n';
		} else {
			n=iapp(b,n,max,g_link_state==LINK_SCAN || stove_link_scan_paused()); b[n++]=';';
			n=iapp(b,n,max,g_disc_done); b[n++]=';';
			n=iapp(b,n,max,g_disc_total); b[n++]=';';
			n=iapp(b,n,max,stove_user_set()); b[n++]=';';
			n=iapp(b,n,max,DP_MAX); b[n++]=';';
			n=iapp(b,n,max,(int)(cnt + tn)); b[n++]=';';
			n=uapp(b,n,max,scanlog_gen()); b[n++]=';';
			n=iapp(b,n,max,stove_link_scan_paused() || !scanlog_room()); b[n++]=';';
			n=iapp(b,n,max,stove_link_board() == BOARD_CLIMA600); b[n++]=';';   /* the page's choice rule */
			n=iapp(b,n,max,scanlog_done()); b[n++]=';';
			{ int k; const range_t *r = stove_link_disc_ranges(&k); n += stove_link_ranges_text(b + n, max - n, r, k); }   /* what the discovery asks */
			b[n++]='\n';
		}
	}
	if (c->lkind == LIST_SCAN) {
		scanent_t e;
		while (n < max-700 && scanlog_get((uint32_t)c->list, &e)) {
			int32_t v; int num = stove_decode(e.key, e.val, &v);
			n = dp_row(b, n, max, e.key, num, v, e.val);
			c->list++;
		}
		c->list = -1;                              /* one piece: the page asks again */
		if (!n) b[n++]='\n';
		return n;
	}
	for (; (uint32_t)c->list < cnt && n < max-700; c->list++) {
		const dp_t *d = &g_dp[c->list];
		n = dp_row(b, n, max, d->key, d->valid, d->val, 0);
	}
	/* then the text answers of the identity letters (textlog.h): key;text;;; */
	for (; (uint32_t)c->list >= cnt && (uint32_t)c->list < cnt + tn && n < max-40; c->list++) {
		scanent_t t = textlog_get((uint32_t)c->list - cnt);
		int k;
		b[n++] = DP_LETTER(t.key); n=iapp(b,n,max,(int)DP_ID(t.key)); b[n++]=';';
		for (k=0;k<12;k++) { char ch=t.val[k]; b[n++] = (ch>=' ' && ch<0x7F && ch!=';') ? ch : '?'; }
		b[n++]=';'; b[n++]=';'; b[n++]=';'; b[n++]='\n';
	}
	if ((uint32_t)c->list >= cnt + tn) c->list = -1;  /* that was the last piece */
	if (!n) b[n++]='\n';                             /* list gone meanwhile: never send 0 bytes */
	return n;
}




static const char *op_text(int q)
{
	return q == 0 ? RESP("200 OK", "Started") : q == -1 ? RESP("409 Conflict", "Busy: another value is being read or written") :
	       q == -3 ? RESP("409 Conflict", "Not written: this is a measured value, not a setting") :
	       RESP("409 Conflict", "Not possible: unknown ID, or a discovery is running");
}

/* POST /dp-write "B20039 12" (raw value), POST /dp-meta "J30070;name;unit;lo;hi[;interval s]" and POST /dp-select "+J30070-B20005..." ('*' first: chosen automatically) */
static int dp_edit(cli_t *c, int he, int name)
{
	const char *pw, *b = c->buf + he, *r;
	int n = c->blen - he, k, cl = hdr_int(c->buf, he, "Content-Length");
	uint32_t key;
	int pn = hdr_str(c->buf, he, "X-OTA-Password", &pw);
	(void)pw; (void)pn;
	if (c->auth != AUTH_OK) r = RESP("401 Unauthorized", "Refused: log in first");
	else if (portal_ota_busy()) r = RESP("409 Conflict", "Refused: an upload is running");
	else if (cl < 0 || n < cl) r = RESP("413 Content Too Large", "Too much at once");
	else if (name == 2) {                          /* write "B20039 12" */
		int32_t v = 0, lo, hi; int neg = cl > 7 && b[7] == '-', i = 7 + neg, q;
		if (cl < 8 || cl > 14 || b[6] != ' ' || !stove_parse_key(b, &key)) i = cl + 1;
		if (i == cl) i++;
		for (; i < cl; i++) { if (b[i] < '0' || b[i] > '9') { i = cl + 1; break; } v = v * 10 + (b[i] - '0'); }
		if (i > cl) r = RESP("400 Bad Request", "Not written: wrong input");
		else {
			q = stove_link_put(key, neg ? -v : v);
			if (q == -4) {
				static char m[120]; int k = 0;
				dp_range(key, &lo, &hi);
				k=sapp(m,k,sizeof(m),RESP("409 Conflict", "Not written: allowed is "));
				k=iapp(m,k,sizeof(m),(int)lo); k=sapp(m,k,sizeof(m)," to "); k=iapp(m,k,sizeof(m),(int)hi); m[k] = 0; r = m;
			} else r = op_text(q);
		}
	}
	else if (name) {                               /* "J30070;name;unit;lo;hi[;interval[;bitwise 0/1]]", lo and hi empty = table limits */
		const char *f[7]; int fl[7], q = 0, x, bw = -1; int32_t lv[2] = { 0, 0 }; uint32_t iv = 0;
		int st = 0;
		for (x = 0; x <= cl; x++) if (x == cl || b[x] == ';') { if (q < 7) { f[q] = b + st; fl[q] = x - st; } q++; st = x + 1; }
		r = 0;
		if (q == 7) {                              /* bitwise: 8 on/off values in ESPHome */
			if (fl[6] == 1 && (f[6][0] == '0' || f[6][0] == '1')) { bw = f[6][0] == '1'; q = 6; }
			else { q = 0; r = RESP("400 Bad Request", "Not saved: bitwise 0 or 1"); }
		}
		if (q == 6) {                              /* interval in s, empty = every round */
			for (x = 0; x < fl[5] && x < 6 && f[5][x] >= '0' && f[5][x] <= '9'; x++) iv = iv * 10u + (uint32_t)(f[5][x] - '0');
			if (x != fl[5] || iv > DPIV_MAX) { q = 0; r = RESP("400 Bad Request", "Not saved: update interval 0 to 65535 s"); }
			else q = 5;
		}
		if (q == 5 && fl[0] == 8 && f[0][6] == '.' && f[0][7] >= '0' && f[0][7] <= '7' && stove_parse_key(f[0], &key) && stove_find(key) >= 0) {
			if (!stove_bitwise(key)) r = RESP("400 Bad Request", "Not saved: the datapoint is not bitwise");
			else if (fl[2] || fl[3] || fl[4] || iv || bw > 0) r = RESP("400 Bad Request", "Not saved: a bit has only a name");
			else {
				k = dpname_set_meta(DP_BITKEY(key, f[0][7] - '0'), f[1], fl[1], "", 0, 0, 0, 0, 0, 0);
				if (!k) esphome_renamed();
				r = !k ? RESP("200 OK", "Saved. Home Assistant reconnects.") : k == 1 ? RESP("200 OK", "Saved.") : k == -2 ? RESP("409 Conflict", "All 128 places are used") :
				    RESP("400 Bad Request", "Not saved: name at most 32 characters (umlauts count twice), no ;");
			}
		} else if (q == 5 && fl[0] == 6 && stove_parse_key(f[0], &key) && stove_find(key) >= 0 && (fl[3] > 0) == (fl[4] > 0)) {
			for (x = 0; x < 2; x++) {
				const char *t = f[3 + x]; int m = fl[3 + x], y = 0, neg = m && t[0] == '-';
				for (y = neg; y < m && t[y] >= '0' && t[y] <= '9' && y < 7; y++) lv[x] = lv[x] * 10 + (t[y] - '0');
				if (y != m || (m && m == neg)) q = 0;
				if (neg) lv[x] = -lv[x];
			}
			if (q) {
				int was = stove_bitwise(key);
				const dpinfo_t *d = dpinfo_find(key);
				if (bw < 0) bw = was;                  /* not given: as it is */
				k = dpname_set_meta(key, f[1], fl[1], f[2], fl[2], fl[3] > 0, lv[0], lv[1], iv, bw != (d && (d->flags & DPF_BITS)));
				if (k >= 0 && stove_bitwise(key) != was) stove_bits_all(key);   /* all 8 bits and the byte */
				if (k >= 0 && was && !stove_bitwise(key)) for (x = 0; x < 8; x++) if (dpname_get(DP_BITKEY(key, x))) { dpname_set_meta(DP_BITKEY(key, x), "", 0, "", 0, 0, 0, 0, 0, 0); k = 0; }
				if (!k) esphome_renamed();
				r = !k ? RESP("200 OK", "Saved. Home Assistant reconnects.") : k == 1 ? RESP("200 OK", "Saved.") : k == -2 ? RESP("409 Conflict", "All 128 places are used") :
				    RESP("400 Bad Request", "Not saved: name at most 32, unit at most 10 characters (umlauts count twice), no ;, lowest limit first");
			}
		}
		if (!r) r = RESP("400 Bad Request", "Not saved: only for datapoints in the ESPHome set");
	} else {
		k = stove_select(b, cl);
		r = !k ? RESP("200 OK", "Selection saved. Home Assistant reconnects.") :
		    k == -2 ? RESP("409 Conflict", "Not saved: more than 128 endpoints") :
		    k == -3 ? RESP("409 Conflict", "Not saved: keep at least one endpoint") :
		    k == -4 ? RESP("409 Conflict", "Not saved: at most 16 bitwise endpoints with some of their bits left out") :
		              RESP("400 Bad Request", "Not saved: unknown endpoint, or a discovery is running");
	}
	return resp_put(c->buf, sizeof(c->buf), r);
}



/* Changing the password needs the current one, except in setup mode, which
   needs access to the module (double-press reset): that is the way back in, and
   except on the first start, when none is set yet (the browser that sets it is
   logged in right away). The old default cannot be set. Afterwards every other
   session ends. */
static int set_password(cli_t *c, int he)
{
	const char *pw, *nw, *r;
	int pn = hdr_str(c->buf, he, "X-OTA-Password", &pw);
	int nn = hdr_str(c->buf, he, "X-OTA-New", &nw), k = AUTH_NONE;
	uint8_t salt[16];
	if (!gAp && otapw_is_set()) k = auth_password(c->ip, pw, pn);
	if (!gAp && otapw_is_set() && k != AUTH_OK)
		r = k < 0 ? RESP("429 Too Many Requests", "Refused: too many wrong passwords, wait and try again")
		          : RESP("401 Unauthorized", "Refused: enter the current password");
	else if (!otapw_ok(nw, nn))
		r = RESP("400 Bad Request", "Not saved: use 8-32 letters, digits or symbols, no spaces, not the default");
	else {
		auth_random(salt);
		if (!otapw_set(nw, nn, salt)) r = RESP("500 Internal Server Error", "Not saved: flash error");
		else {
			char tok[32], *b = c->buf;
			int n = 0, max = (int)sizeof(c->buf);
			auth_session_end_all();
			auth_session_new(AUTH_OK, tok);
			n=sapp(b,n,max,"HTTP/1.0 200 OK\r\nSet-Cookie: s=");
			memcpy(b + n, tok, 32); n += 32;
			n=sapp(b,n,max,"; Path=/; HttpOnly; SameSite=Strict\r\nContent-Type:text/plain\r\nConnection:close\r\n\r\n");
			return sapp(b,n,max,"Password saved.");
		}
	}
	return resp_put(c->buf, sizeof(c->buf), r);
}

/* "#connected mac;dBm;dns ok;fixed mac or auto;ssid", then one line per access
   point found: "mac;channel;dBm;open;ssid" */
static int page_networks(char *b, int max)
{
	uint8_t pin[6];
	int n=0, i;
	n=sapp(b,n,max,HDR_TXT); n=sapp(b,n,max,"#");
	n=macapp(b,n,max,g_ap_mac); b[n++]=';';
	n=iapp(b,n,max,g_ap_rssi); b[n++]=';';
	n=iapp(b,n,max,g_ap_dns); b[n++]=';';
	if (join_pin_get(pin)) n=macapp(b,n,max,pin); else n=sapp(b,n,max,"auto");
	b[n++]=';'; n=sapp(b,n,max,join_ssid()); b[n++]='\n';
	for (i=0;i<g_net_count;i++) {
		if (n > max-70) break;
		n=macapp(b,n,max,g_nets[i].mac); b[n++]=';';
		n=iapp(b,n,max,g_nets[i].ch); b[n++]=';';
		n=iapp(b,n,max,g_nets[i].rssi); b[n++]=';';
		n=iapp(b,n,max,g_nets[i].auth==1); b[n++]=';';
		n=sapp(b,n,max,g_nets[i].ssid); b[n++]='\n';
	}
	return n;
}



static int set_ap(cli_t *c, int he)
{
	const char *pw, *ap, *r;
	uint8_t mac[6];
	int pn = hdr_str(c->buf, he, "X-OTA-Password", &pw);
	int an = hdr_str(c->buf, he, "X-AP", &ap);
	int aut = an == 4 && !strncmp(ap, "auto", 4);
	(void)pw; (void)pn;
	if (c->auth != AUTH_OK) r = RESP("401 Unauthorized", "Refused: log in first");
	else if (portal_ota_busy()) r = RESP("409 Conflict", "Refused: an upload is running");
	else if (!aut && !mac_parse(ap, an, mac)) r = RESP("400 Bad Request", "Not a MAC address");
	else {
		join_pin_set(aut ? 0 : mac);
		c->reboot_after = WLR_SETTINGS;
		r = RESP("200 OK", "Saved, restarting. Back in ~15 s.");
	}
	return resp_put(c->buf, sizeof(c->buf), r);
}



static int do_login(cli_t *c, int he)
{
	const char *pw;
	char tok[32], *b = c->buf;
	int pn = hdr_str(c->buf, he, "X-OTA-Password", &pw), k, n = 0, max = (int)sizeof(c->buf);
	k = auth_password(c->ip, pw, pn);
	if (k < 0) {
		n=sapp(b,n,max,"HTTP/1.0 429 Too Many Requests\r\nContent-Type:text/plain\r\nConnection:close\r\n\r\nToo many wrong passwords: wait ");
		n=iapp(b,n,max,-k); return sapp(b,n,max," s and try again.");
	}
	if (k == AUTH_NONE) return resp_put(b, max, RESP("401 Unauthorized", "Wrong password."));
	auth_session_new(k, tok);
	n=sapp(b,n,max,"HTTP/1.0 200 OK\r\nSet-Cookie: s=");
	memcpy(b + n, tok, 32); n += 32;
	n=sapp(b,n,max,"; Path=/; HttpOnly; SameSite=Strict\r\nContent-Type:text/plain\r\nConnection:close\r\n\r\n");
	return sapp(b,n,max,k == AUTH_CHANGE ? "CHANGE" : "OK");
}

/* every request but the login itself needs a session; while no password is set
   (first start), only the page that sets one, without a login.
   0 = go on, else the response is in c->buf */
static int gate(cli_t *c, int he)
{
	const char *b = c->buf, *v;
	char *o = c->buf;
	int n = 0, max = (int)sizeof(c->buf), page, w, k;
	int pwpage = !strncmp(b, "GET /update", 11) || !strncmp(b, "GET /page.txt", 13), pwset = !strncmp(b, "POST /ota-password ", 19);
	if (web_blocked()) return resp_put(o, max, WEB_OFF);
	/* these check the password themselves (once: a wrong one counts once) */
	k = auth_of(c, he, !(pwset || !strncmp(b, "POST /login ", 11)));
	{	/* a page (to be sent to the login), or data for a script? */
		const char *e = strchr(b, ' ');
		page = !strncmp(b, "GET ", 4) && strncmp(b, "GET /dp-", 8);
		if (e) for (e++; *e && *e != ' ' && *e != '?'; e++) if (*e == '.') page = 0;   /* /x.txt, /x.js */
	}
	if (!strncmp(b, "GET /home.svg", 13) || !strncmp(b, "GET /ui.txt", 11)) return 0;   /* the home icon and the pages: no secret, also before a password is set */
	if (!otapw_is_set()) {	/* first start: only setting a password, no login */
		if (pwpage || pwset) return 0;
		if (page)
			return sapp(o,0,max,"HTTP/1.0 302 Found\r\nLocation: /update\r\nConnection:close\r\n\r\n");
		return resp_put(o, max, RESP("403 Forbidden", "Set a password first (/update)"));
	}
	if (!strncmp(b, "GET /login", 10) || !strncmp(b, "POST /login ", 11) || !strncmp(b, "GET /logout", 11) || !strncmp(b, "GET /page.txt", 13)) return 0;
	if (gAp && (pwpage || pwset)) return 0;                    /* the way back in */
	if (k == AUTH_OK) return 0;
	if (k == AUTH_CHANGE && (pwpage || pwset)) return 0;
	if (pwset && otapw_is_set()) return 0;                     /* checks the current password itself */
	if (page) {
		n=sapp(o,n,max,"HTTP/1.0 302 Found\r\nLocation: ");
		n=sapp(o,n,max,k == AUTH_CHANGE ? "/update" : "/login");
		return sapp(o,n,max,"\r\nConnection:close\r\n\r\n");
	}
	if (k == AUTH_CHANGE) return resp_put(o, max, RESP("403 Forbidden", "Set your own password first (/update)"));
	if (hdr_str(b, he, "X-OTA-Password", &v) > 0 && (w = (int)auth_locked(c->ip)) > 0) {
		n=sapp(o,n,max,"HTTP/1.0 429 Too Many Requests\r\nContent-Type:text/plain\r\nConnection:close\r\n\r\nToo many wrong passwords: wait ");
		n=iapp(o,n,max,w); return sapp(o,n,max," s and try again.");
	}
	return resp_put(o, max, RESP("401 Unauthorized", "Log in first (/login)"));
}

/* ---------- request dispatch ---------- */
static void handle_request(cli_t *c)
{
	int he = find_hdr_end(c->buf, c->blen);
	int n;
	c->buf[c->blen < (int)sizeof(c->buf) ? c->blen : (int)sizeof(c->buf)-1] = 0;

	if ((n = gate(c, he)) > 0) { tx_start(c, n); return; }
	if (!strncmp(c->buf, "POST /web-on ", 13)) {          /* behind the login (gate) */
		n = web_set(1) ? sapp(c->buf,0,sizeof(c->buf),"HTTP/1.0 303 See Other\r\nLocation: /\r\nConnection:close\r\n\r\n")
		               : resp_put(c->buf, sizeof(c->buf), RESP("500 Internal Server Error", "Could not save"));
		esphome_web_changed();
	} else if (!strncmp(c->buf, "GET /home.svg", 13)) {
		tx_start_p(c, FILE_HOME_SVG, sizeof(FILE_HOME_SVG) - 1);
		return;
	} else if (!strncmp(c->buf, "GET /ui.txt", 11)) {
		tx_start_p(c, FILE_UI, sizeof(FILE_UI) - 1);
		return;
	} else if (!strncmp(c->buf, "GET /login", 10)) {
		tx_page(c, "login");
		return;
	} else if (!strncmp(c->buf, "GET /page.txt", 13)) {     /* what /login and /update show; open like them */
		n=sapp(c->buf,0,sizeof(c->buf),"HTTP/1.0 200 OK\r\nContent-Type:text/plain\r\nCache-Control:no-store\r\nConnection:close\r\n\r\npw=");
		c->buf[n++]=(char)('0'+otapw_is_set()); n=sapp(c->buf,n,sizeof(c->buf)," ap="); c->buf[n++]=(char)('0'+(gAp!=0));
		n=sapp(c->buf,n,sizeof(c->buf)," auth="); c->buf[n++]=(char)('0'+(c->auth == AUTH_OK));
	} else if (!strncmp(c->buf, "POST /login ", 11)) {
		n = do_login(c, he);
	} else if (!strncmp(c->buf, "GET /logout", 11)) {
		const char *v; int k = hdr_str(c->buf, he, "Cookie", &v);
		if (k > 0) auth_session_end(v, k);
		n = sapp(c->buf, 0, sizeof(c->buf), "HTTP/1.0 302 Found\r\nLocation: /login\r\nSet-Cookie: s=; Path=/; Max-Age=0\r\nConnection:close\r\n\r\n");
	} else if (gAp && !strncmp(c->buf, "POST /save", 10)) {
		char ssid[33], psk[65], ap[24];
		uint8_t mac[6];
		int apn;
		int bodylen = c->blen - he;
		form_field(c->buf+he, bodylen, "ssid", ssid, sizeof(ssid));
		form_field(c->buf+he, bodylen, "psk",  psk,  sizeof(psk));
		apn = form_field(c->buf+he, bodylen, "ap", ap, sizeof(ap));
		if (ssid[0] && (!apn || mac_parse(ap, apn, mac))) {
			join_pin_set(apn ? mac : 0);
			app_save_creds(ssid, psk, psk[0] ? 2 : 1);
			c->reboot_after = WLR_SETTINGS;
			tx_page(c, "saved");
		} else tx_page(c, "setup");
		return;
	} else if (!strncmp(c->buf, "POST /ota-password ", 19)) {
		n = set_password(c, he);
#ifdef STOVE_SIM
	} else if (!strncmp(c->buf, "POST /stove-sim", 15)) {
		/* TEST BUILDS ONLY: configure the simulated stove board, or "CLEAR" */
		int bodylen = c->blen - he, r = -1;
		if (bodylen >= 5 && !strncmp(c->buf + he, "CLEAR", 5)) stove_forget();
		else r = stove_sim_config(c->buf + he, bodylen);
		n = sapp(c->buf, 0, sizeof(c->buf), "HTTP/1.0 200 OK\r\nConnection:close\r\n\r\nsim=");
		n = iapp(c->buf, n, sizeof(c->buf), r);
#endif
	} else if (!strncmp(c->buf, "GET /encryption", 15)) {
		tx_page(c, "encryption");
		return;
	} else if (!strncmp(c->buf, "GET /apikey.txt", 15)) {
		char k[45];
		n=sapp(c->buf,0,sizeof(c->buf),"HTTP/1.0 200 OK\r\nContent-Type:text/plain\r\nCache-Control:no-store\r\nConnection:close\r\n\r\n");
		n=sapp(c->buf,n,sizeof(c->buf),apikey_b64(k) ? k : "off");
	} else if (!strncmp(c->buf, "GET /status.txt", 15)) {
		n = page_status_txt(c->buf, sizeof(c->buf));
	} else if (!strncmp(c->buf, "POST /api-key ", 14)) {   /* X-Key: new / off / base64 of 32 bytes */
		const char *v; uint8_t key[32]; int vn = hdr_str(c->buf, he, "X-Key", &v), ok;
		if (vn == 3 && !strncmp(v, "off", 3)) ok = apikey_set(0);
		else if (vn == 3 && !strncmp(v, "new", 3)) { auth_random(key); auth_random(key + 16); ok = apikey_set(key); }
		else ok = apikey_from_b64(v, vn, key) && apikey_set(key);
		if (ok) esphome_drop_all();
		n = resp_put(c->buf, sizeof(c->buf), ok ? RESP("200 OK", "Saved. Enter the key in Home Assistant when it asks (or remove it there if off).")
		                                        : RESP("400 Bad Request", "Not saved: new, off, or a key of 44 base64 characters"));
	} else if (!gAp && !strncmp(c->buf, "POST /stove-rescan", 18)) {
		const char *v; int vn = hdr_str(c->buf, he, "X-Range", &v), k;
		if (vn <= 0) {                             /* the status page's button: the list of the connected device */
			stove_link_rescan();
			n = sapp(c->buf,0,sizeof(c->buf),"HTTP/1.0 303 See Other\r\nLocation: /datapoints?d=1\r\nConnection:close\r\n\r\n");   /* the page follows the discovery */
		} else if ((k = stove_link_rescan_ranges(v, vn)) > 0) {
			n = sapp(c->buf,0,sizeof(c->buf),"HTTP/1.0 200 OK\r\nContent-Type:text/plain\r\nConnection:close\r\n\r\nDiscovery started: ");
			n = iapp(c->buf,n,sizeof(c->buf),k); n = sapp(c->buf,n,sizeof(c->buf)," IDs.");
		} else n = resp_put(c->buf, sizeof(c->buf), k == -2 ? RESP("400 Bad Request", "Not started: outside what a discovery may ask (see Everything)")
		                                         : k == -3 ? RESP("400 Bad Request", "Not started: at most 48 ranges")
		                                         : RESP("400 Bad Request", "Not started: IDs like B20000-20197 J30000-30255 D10000"));
	} else if (!strncmp(c->buf, "GET /dp-ranges.txt", 18)) {   /* the lists per device; first line: the connected device's */
		int i, k; const range_t *r;
		static const char *const nm[3] = { "Clima600", "4Heat stoves (named IDs)", "Everything" };
		n = sapp(c->buf,0,sizeof(c->buf),"HTTP/1.0 200 OK\r\nContent-Type:text/plain\r\nCache-Control:no-store\r\nConnection:close\r\n\r\n#");
		n = iapp(c->buf,n,sizeof(c->buf),stove_link_preset_default());
		for (i = 0; i < 3; i++) {
			c->buf[n++] = '\n'; n = sapp(c->buf,n,sizeof(c->buf),nm[i]); c->buf[n++] = ';';
			if (stove_link_preset(i)) n = sapp(c->buf,n,sizeof(c->buf),stove_link_preset(i));
			else { r = stove_link_all_ranges(&k); n += stove_link_ranges_text(c->buf + n, (int)sizeof(c->buf) - n, r, k); }
		}
		c->buf[n++] = '\n';
	} else if (!strncmp(c->buf, "GET /stove.txt", 14)) {
		n = page_stove_txt(c->buf, sizeof(c->buf));
	} else if (!strncmp(c->buf, "GET /scan.txt?from=", 19)) {   /* also frees what is before */
		const char *p = c->buf + 19;
		c->list = 0; c->lkind = LIST_SCAN; c->lhead = 1;
		while (*p >= '0' && *p <= '9' && c->list < 100000) c->list = c->list * 10 + (*p++ - '0');
		scanlog_ack((uint32_t)c->list, gNow);
		if ((uint32_t)c->list < scanlog_first()) c->list = (int32_t)scanlog_first();
		n = list_fill(c);
	} else if (!strncmp(c->buf, "GET /datapoints.txt", 19)) {
		c->list = 0; c->lkind = LIST_DP; c->lhead = 1;
		n = list_fill(c);
#ifndef NO_RESEARCH
	} else if (!strncmp(c->buf, "GET /sniff.txt", 14)) {
		pb_from(c, 14, LIST_SNIFF, PB_SNIFF);
		n = list_fill(c);
	} else if (!strncmp(c->buf, "GET /sniff", 10)) {
		tx_page(c, "sniff");
		return;
	} else if (!gAp && (!strncmp(c->buf, "POST /sniff-start", 17) || !strncmp(c->buf, "POST /sniff-stop", 16))) {
		const char *pw, *v; int pn = hdr_str(c->buf, he, "X-OTA-Password", &pw), vn, k;
		uint32_t baud = 0, sec = 0;
		vn = hdr_str(c->buf, he, "X-Baud", &v); for (k = 0; k < vn && v[k] >= '0' && v[k] <= '9' && baud < 1000000u; k++) baud = baud * 10u + (uint32_t)(v[k] - '0');
		vn = hdr_str(c->buf, he, "X-Seconds", &v); for (k = 0; k < vn && v[k] >= '0' && v[k] <= '9' && sec < 100000u; k++) sec = sec * 10u + (uint32_t)(v[k] - '0');
		(void)pw; (void)pn;
		if (c->auth != AUTH_OK) n = resp_put(c->buf, sizeof(c->buf), RESP("401 Unauthorized", "Refused: log in first"));
		else if (!strncmp(c->buf, "POST /sniff-stop", 16)) { stove_link_sniff_stop(); n = resp_put(c->buf, sizeof(c->buf), RESP("200 OK", "Stopped")); }
		else { k = stove_link_sniff(baud ? baud : 9600u, sec ? sec : 600u);
			n = resp_put(c->buf, sizeof(c->buf), k > 0 ? RESP("200 OK", "Listening") : k < 0 ? RESP("400 Bad Request", "Baud 1200-250000, at most 3600 s")
			             : RESP("409 Conflict", "Busy: discovery (also one waiting for the Datapoints page), probe or listening running")); }
	} else if (!strncmp(c->buf, "GET /probe.txt", 14)) {
		pb_from(c, 14, LIST_PROBE, PB_PROBE);
		n = list_fill(c);
	} else if (!strncmp(c->buf, "GET /probe", 10)) {
		tx_page(c, "probe");
		return;
	} else if (!gAp && !strncmp(c->buf, "POST /probe-start", 17)) {
		const char *pw, *l, *r; int pn = hdr_str(c->buf, he, "X-OTA-Password", &pw), ln = hdr_str(c->buf, he, "X-Letters", &l), rn = hdr_str(c->buf, he, "X-Range", &r), k, j;
		uint32_t rg[2] = { 0, PROBE_PATTERN };      /* X-Range: "10000-10255" */
		if (rn > 0) {
			rg[0] = rg[1] = 0; j = 0;
			for (k = 0; k < rn; k++) {
				if (r[k] >= '0' && r[k] <= '9' && rg[j] < 100000u) rg[j] = rg[j] * 10u + (uint32_t)(r[k] - '0');
				else if (r[k] == '-' && !j) j = 1;
				else { rg[0] = 1; rg[1] = 0; break; }      /* refused below */
			}
			if (!j) rg[1] = rg[0];
		}
		(void)pw; (void)pn;
		n = resp_put(c->buf, sizeof(c->buf), c->auth != AUTH_OK ? RESP("401 Unauthorized", "Refused: log in first")
		             : (k = ln > 0 ? stove_link_probe(l, ln, rg[0], rg[1]) : stove_link_probe(PROBE_DEFAULT, sizeof(PROBE_DEFAULT) - 1, rg[0], rg[1])) > 0 ? RESP("200 OK", "Probe started")
		             : k < 0 ? RESP("400 Bad Request", "Letters: only " PROBE_ALLOWED " (B and J write); range: from-to, at most 5000 IDs") : RESP("409 Conflict", "Busy: discovery (also one waiting for the Datapoints page), probe or listening running"));
#endif
	} else if (!strncmp(c->buf, "GET /datapoints", 15)) {
		tx_page(c, "datapoints");
		return;
	} else if (!strncmp(c->buf, "GET /dp-read?", 13)) {
		uint32_t key;
		n = resp_put(c->buf, sizeof(c->buf), op_text(stove_parse_key(c->buf + 13, &key) ? stove_link_get(key) : -2));
	} else if (!strncmp(c->buf, "GET /dp-op", 10)) {   /* "B20039;state;value", see stove_link_result() */
		uint32_t key; int32_t v; int st = stove_link_result(&key, &v);
		n = resp_put(c->buf, sizeof(c->buf), RESP("200 OK", ""));
		c->buf[n++] = key ? DP_LETTER(key) : '-'; n=iapp(c->buf,n,sizeof(c->buf),(int)DP_ID(key)); c->buf[n++]=';';
		n=iapp(c->buf,n,sizeof(c->buf),st); c->buf[n++]=';'; n=iapp(c->buf,n,sizeof(c->buf),(int)v);
	} else if (!gAp && !strncmp(c->buf, "POST /dp-write ", 15)) {
		n = dp_edit(c, he, 2);
	} else if (!gAp && !strncmp(c->buf, "POST /dp-meta ", 14)) {
		n = dp_edit(c, he, 1);
	} else if (!gAp && !strncmp(c->buf, "POST /dp-select ", 16)) {
		n = dp_edit(c, he, 0);
	} else if (!gAp && !strncmp(c->buf, "POST /wifi-ap ", 14)) {
		n = set_ap(c, he);
	} else if (!gAp && !strncmp(c->buf, "POST /wifi-find?", 16)) {   /* ?1 start, ?0 stop */
		if (c->buf[16] == '1') wififind_start(gNow); else wififind_stop();
		n = sapp(c->buf, 0, sizeof(c->buf), HDR_TXT);
		n += wififind_text(c->buf + n, (int)sizeof(c->buf) - n);
	} else if (!strncmp(c->buf, "GET /wifi-find.txt", 18)) {
		n = sapp(c->buf, 0, sizeof(c->buf), HDR_TXT);
		n += wififind_text(c->buf + n, (int)sizeof(c->buf) - n);
	} else if (!strncmp(c->buf, "GET /networks.txt", 17)) {
		n = page_networks(c->buf, sizeof(c->buf));
	} else if (!strncmp(c->buf, "GET /wifilog.txt", 16)) {
		c->list = 0; c->lkind = LIST_WLOG;
		n = list_fill(c);
	} else if (!gAp && !strncmp(c->buf, "GET /wifi", 9)) {
		tx_page(c, "wifi");
		return;
	} else if (!strncmp(c->buf, "GET /update", 11)) {
		tx_page(c, "update");
		return;
	} else if (gAp && !strncmp(c->buf, "GET /rescan", 11)) {
		c->rescan_after = 1;
		tx_page(c, "rescan");
		return;
	} else {
		if (gAp) tx_page(c, "setup");
		else     tx_page(c, "status");
		return;
	}
	tx_start(c, n);
}

static int request_complete(cli_t *c)
{
	int he = find_hdr_end(c->buf, c->blen);
	if (he < 0) return 0;
	if (!strncmp(c->buf, "POST", 4)) {
		int cl = hdr_int(c->buf, he, "Content-Length");
		if (cl < 0) cl = 0;
		return (c->blen - he) >= cl;
	}
	return 1;  /* GET */
}

/* ---------- DNS ---------- */
static void dns_reply(tstrSocketRecvMsg *r)
{
	int qlen = r->s16BufferSize, o;
	if (qlen < 12 || qlen > (int)sizeof(gDnsResp)-20) return;
	memcpy(gDnsResp, r->pu8Buffer, qlen);
	gDnsResp[2]=0x81; gDnsResp[3]=0x80;   /* response, recursion available */
	gDnsResp[6]=0x00; gDnsResp[7]=0x01;   /* ANCOUNT = 1 */
	o = qlen;
	gDnsResp[o++]=0xC0; gDnsResp[o++]=0x0C;              /* name -> offset 12 */
	gDnsResp[o++]=0x00; gDnsResp[o++]=0x01;              /* type A  */
	gDnsResp[o++]=0x00; gDnsResp[o++]=0x01;              /* class IN */
	gDnsResp[o++]=0; gDnsResp[o++]=0; gDnsResp[o++]=0; gDnsResp[o++]=60; /* TTL */
	gDnsResp[o++]=0x00; gDnsResp[o++]=0x04;              /* RDLENGTH 4 */
	gDnsResp[o++]=gIp[0]; gDnsResp[o++]=gIp[1]; gDnsResp[o++]=gIp[2]; gDnsResp[o++]=gIp[3];
	sendto(gDns, gDnsResp, (uint16)o, 0,
	       (struct sockaddr *)&r->strRemoteAddr, sizeof(struct sockaddr_in));
}

/* ---------- socket callback ---------- */
/* A piece was sent (ok), failed, or its SEND event is overdue: next piece or close. */
static void tx_done(cli_t *c, int ok)
{
	if (c->txsent < c->txtotal) { tx_next(c); return; }
	if (c->list >= 0) { tx_start(c, list_fill(c)); return; }   /* next piece of the datapoint list */
	{ uint8_t rb = c->reboot_after, rs = c->rescan_after;
	  if (ok) wifilog_web(1);
	  close(c->s); cli_free(c);
	  if (rb) { wifilog_ev(WL_REBOOT, 0, 0, rb); mb_log("reboot after action"); reboot(); }
	  else if (rs) g_rescan = 1; }
}

void portal_sock_cb(int8_t sock, uint8_t u8Msg, void *pvMsg)
{
	if (join_sock_cb(sock, u8Msg, pvMsg)) return;
	if (esphome_owns(sock)) { esphome_sock_cb(sock, u8Msg, pvMsg); return; }
	MB.sock_evt = ((uint32_t)(uint8_t)sock << 16) | u8Msg;

	if (sock == gDns) {
		switch (u8Msg) {
		case SOCKET_MSG_BIND: {
			tstrSocketBindMsg *m=(tstrSocketBindMsg*)pvMsg;
			if (m && m->status==0) recvfrom(gDns, gDnsBuf, sizeof(gDnsBuf), 0);
		} break;
		case SOCKET_MSG_RECVFROM: {
			tstrSocketRecvMsg *r=(tstrSocketRecvMsg*)pvMsg;
			if (r && r->s16BufferSize>0) dns_reply(r);
			recvfrom(gDns, gDnsBuf, sizeof(gDnsBuf), 0);
		} break;
		default: break;
		}
		return;
	}

	if (sock == gHttp) {
		switch (u8Msg) {
		case SOCKET_MSG_BIND: {
			tstrSocketBindMsg *m=(tstrSocketBindMsg*)pvMsg;
			if (m && m->status==0) { if (listen(gHttp, 3) < 0) gHttpOk = -1; }
			else gHttpOk = -1;
		} break;
		case SOCKET_MSG_LISTEN: {
			tstrSocketListenMsg *m=(tstrSocketListenMsg*)pvMsg;
			gHttpOk = (m && m->status==0) ? 1 : -1;
		} break;
		case SOCKET_MSG_ACCEPT: {
			tstrSocketAcceptMsg *a=(tstrSocketAcceptMsg*)pvMsg;
			if (a && a->sock>=0) {
				cli_t *c;
				/* the WINC reused this id: any slot still holding it is dead */
				portal_forget_sock(a->sock);
				esphome_forget_sock(a->sock);
				c=cli_alloc(a->sock);
				auth_mix(a->strAddr.sin_addr.s_addr ^ ((uint32_t)a->strAddr.sin_port << 16));
				if (c) { c->ip = a->strAddr.sin_addr.s_addr; c->auth = AUTH_NONE; }
				wifilog_web(0);
				if (c) recv(c->s, c->buf, sizeof(c->buf)-1, 20000);
				else   close(a->sock);
			}
		} break;
		default: break;
		}
		return;
	}

	/* client sockets */
	{
		cli_t *c=cli_find(sock);
		if (!c) return;
		c->last = gNow;
		switch (u8Msg) {
		case SOCKET_MSG_RECV: {
			tstrSocketRecvMsg *r=(tstrSocketRecvMsg*)pvMsg;
			int n, he, bodyhave;
			if (c->watch && r && (r->s16BufferSize > 0 || r->s16BufferSize == SOCK_ERR_TIMEOUT)) {
				if (!r->u16RemainingSize || r->s16BufferSize < 0) recv(c->s, gDrain, sizeof(gDrain), 20000);
				break;
			}
			if (!r || r->s16BufferSize<=0) {
				/* Peer closed/reset: the WINC already freed the socket and may have
				   reused its id, so close() only on our own timeout (see esphome_api.c). */
				if (r && r->s16BufferSize == SOCK_ERR_TIMEOUT) close(c->s);
				cli_free(c); break; }
			n = r->s16BufferSize;

			if (c->mode) {                        /* OTA streaming: recv into buf[0] */
				if (c->mode==1) ota_feed((const uint8_t*)c->buf, (uint32_t)n);
				c->ota_written += (uint32_t)n;
				if (c->ota_written >= c->ota_total) {
					ota_reply(c);
				} else {
					recv(c->s, c->buf, sizeof(c->buf)-1, 20000);
				}
				break;
			}

			c->blen += n;
			he = find_hdr_end(c->buf, c->blen);
			if (he>=0 && !strncmp(c->buf, "POST /ota ", 10)) {   /* switch to streaming */
				int cl = hdr_int(c->buf, he, "Content-Length"); if (cl<0) cl=0;
				c->deny = ota_refusal(c, he);
				c->mode = c->deny ? 2 : 1;
				if (c->mode==1) ota_begin((uint32_t)cl);
				c->ota_total=(uint32_t)cl; c->ota_written=0;
				bodyhave = c->blen - he;
				if (bodyhave>0){ if (c->mode==1) ota_feed((const uint8_t*)(c->buf+he),(uint32_t)bodyhave); c->ota_written=(uint32_t)bodyhave; }
				if (c->ota_written >= c->ota_total) {
					ota_reply(c);
				} else {
					recv(c->s, c->buf, sizeof(c->buf)-1, 20000);
				}
				break;
			}

			if (request_complete(c)) handle_request(c);
			else if (c->blen < (int)sizeof(c->buf)-1)
				recv(c->s, c->buf+c->blen, (uint16)(sizeof(c->buf)-1-c->blen), 20000);
			else handle_request(c);   /* buffer full: serve what we have */
		} break;
		case SOCKET_MSG_SEND: {
			if (c->list >= 0 && pvMsg && *(sint16 *)pvMsg < 0) {
				cli_free(c);                       /* client gone mid-list; no close(), as for recv */
				break;
			}
			tx_done(c, !pvMsg || *(sint16 *)pvMsg >= 0);
		} break;
		default: break;
		}
	}
}

/* ---------- lifecycle ---------- */
/* closed on purpose counts as open: the server check must not restart it */
int portal_listening(void) { return gWebShut ? 1 : gHttpOk; }

static void http_open(void){
	struct sockaddr_in a;
	memset(&a,0,sizeof(a));
	a.sin_family=AF_INET; a.sin_addr.s_addr=0; a.sin_port=_htons(80);
	gHttp = socket(AF_INET, SOCK_STREAM, 0);
	gHttpOk = gHttp >= 0 ? 0 : -1;
	if (gHttp >= 0) bind(gHttp,(struct sockaddr*)&a,sizeof(a));
}

static void http_close(void){
	int i;
	for (i=0;i<NCLI;i++) if (gCli[i].used){ close(gCli[i].s); gCli[i].used=0; }
	if (gHttp>=0){ close(gHttp); gHttp=-1; }
	gHttpOk = 0;
}

/* Web interface switch in HA off (and paired, 5 min after a reset over, not in
   setup mode): no web server at all, port 80 refuses connections. Switched on
   again: port 80 is opened again and checked like after a start. */
static void web_switch(void){
	int off;
	if (!gRun) return;
	off = web_blocked();
	if (off && !gWebShut) {
		http_close(); gWebShut = 1;
		mb_log("portal: web server off (Home Assistant)");
	} else if (!off && gWebShut) {
		gWebShut = 0; http_open();
		mb_log("portal: web server on");
		srv_check_started(gNow);
	}
}

void portal_start(uint8_t ap_mode, uint32_t own_ip_le)
{
	struct sockaddr_in a;
	int i;
	gAp = ap_mode;
	gIp[0]=own_ip_le&0xff; gIp[1]=(own_ip_le>>8)&0xff; gIp[2]=(own_ip_le>>16)&0xff; gIp[3]=(own_ip_le>>24)&0xff;
	for (i=0;i<NCLI;i++) gCli[i].used=0;

	memset(&a,0,sizeof(a));
	a.sin_family=AF_INET; a.sin_addr.s_addr=0;

	gRun = 1;
	gWebShut = web_blocked();
	if (gWebShut) { gHttp = -1; gHttpOk = 0; } else http_open();

	if (ap_mode) {
		gDns = socket(AF_INET, SOCK_DGRAM, 0);
		if (gDns >= 0) { a.sin_port=_htons(53); bind(gDns,(struct sockaddr*)&a,sizeof(a)); }
	} else {
		gDns = -1;
	}
	mb_log(ap_mode ? "portal: AP config up" : "portal: STA status up");
}

void portal_stop(void)
{
	gRun = 0; gWebShut = 0;
	http_close();
	if (gDns >=0){ close(gDns);  gDns =-1; }
}
