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
#include "probe.h"
#include "textlog.h"
#include "scanlog.h"
#include "wifi_join.h"
#include "wifilog.h"
#include "endpoints.h"
#include "dpname.h"
#include "dpinfo.h"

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
extern const char *ota_http_page(void);

#define NCLI 3
enum { LIST_DP, LIST_SHORT, LIST_WLOG, LIST_CHANGES, LIST_PROBE };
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
	int32_t  lend;             /* LIST_PROBE: stop before this entry */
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
#define PAGE_TAIL_RESERVE 540

static cli_t  gCli[NCLI];
static SOCKET gDns  = -1;
static SOCKET gHttp = -1;
static int8_t gHttpOk;     /* 1 = listening, 0 = not yet, -1 = failed */
static uint8_t gAp;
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
void portal_tick(uint32_t ms){
	int i;
	gNow = ms;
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

/* Value of a request header in b[0..n) (trimmed); returns its length, 0 if absent. */
static int hdr_str(const char *b, int n, const char *name, const char **val)
{
	int nl = (int)strlen(name), i, e;
	*val = b;
	for (i = 1; i + nl < n; i++) {
		if (b[i-1] != '\n' || b[i+nl] != ':' || strncasecmp(b+i, name, nl)) continue;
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

/* May this client upload now? 0 = yes, else the refusal to send. */
static const char *ota_refusal(const cli_t *c, int he){
	const char *pw; int i, n;
	n = hdr_str(c->buf, he, "X-OTA-Password", &pw);
	if (!otapw_check(pw, n)) return RESP("401 Unauthorized", "Refused: wrong or missing upload password");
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
		if (!strncasecmp(b+i, name, nl)) {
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
static const char HDR_HTML[] = HDR_HTML_S;

/* shared <head> + CSS (compact) */
#define HEAD_S \
	"<!doctype html><meta name=viewport content='width=device-width,initial-scale=1'>" \
	"<title>4Heat</title><style>" \
	"body{font-family:system-ui,Segoe UI,Roboto,sans-serif;max-width:430px;margin:22px auto;padding:0 16px;color:#222}" \
	"h2{color:#c0392b;margin:.2em 0}label{font-size:13px;color:#666}" \
	"select,input,button{width:100%;padding:9px;margin:5px 0;box-sizing:border-box;font-size:16px;border:1px solid #ccc;border-radius:7px}" \
	"button{background:#c0392b;color:#fff;border:0;font-weight:600}a{color:#c0392b}" \
	"</style>"
static const char HEAD[] = HEAD_S;

/* append helpers (bounded) */
static int sapp(char *b, int n, int max, const char *s){
	int l=(int)strlen(s); if (n+l < max){ memcpy(b+n,s,l); n+=l; } return n;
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

/* network names come from strangers' access points: escape them */
static int happ(char *b, int n, int max, const char *s)
{
	char t[8];
	for (; *s; s++) {
		t[0]=*s; t[1]=0;
		n=sapp(b,n,max, *s=='<' ? "&lt;" : *s=='>' ? "&gt;" : *s=='&' ? "&amp;" : *s=='"' ? "&quot;" : t);
	}
	return n;
}

/* Dropdown entry for g_nets[i]. aps > 0: the whole network ("0" + name),
   aps = 0: only this access point ("1" + MAC + name). */
static int net_option(char *b, int n, int max, int i, int aps)
{
	char o[520];
	int k=0, m=sizeof(o);
	k=sapp(o,k,m,"<option value=\"");
	if (!aps) { k=sapp(o,k,m,"1"); k=macapp(o,k,m,g_nets[i].mac); } else k=sapp(o,k,m,"0");
	k=happ(o,k,m,g_nets[i].ssid);
	k=sapp(o,k,m,"\">");
	k=happ(o,k,m,g_nets[i].ssid);
	if (aps > 1) { k=sapp(o,k,m," - Automatic, "); k=iapp(o,k,m,aps); k=sapp(o,k,m," access points"); }
	if (!aps) { k=sapp(o,k,m," - "); k=macapp(o,k,m,g_nets[i].mac); }
	k=sapp(o,k,m," ("); k=iapp(o,k,m,g_nets[i].rssi); k=sapp(o,k,m," dBm)");
	if (g_nets[i].auth != 1) k=sapp(o,k,m," \xF0\x9F\x94\x92");  /* lock emoji */
	k=sapp(o,k,m,"</option>");
	o[k]=0;
	return n + k < max - PAGE_TAIL_RESERVE ? sapp(b,n,max,o) : n;   /* keep room for the form tail */
}

/* access points with the name of g_nets[i]; 0 if i is not the strongest of them */
static int net_group(int i)
{
	int j, c=0;
	for (j=0;j<g_net_count;j++) {
		if (strcmp(g_nets[j].ssid, g_nets[i].ssid)) continue;
		if (g_nets[j].rssi > g_nets[i].rssi || (g_nets[j].rssi == g_nets[i].rssi && j < i)) return 0;
		c++;
	}
	return c;
}

static int page_setup(char *b, int max)
{
	int n=0, i;
	n=sapp(b,n,max,HDR_HTML);
	n=sapp(b,n,max,HEAD);
	n=sapp(b,n,max,"<h2>4Heat Wi-Fi Setup</h2><form method=POST action=/save>"
	               "<label>Network</label>"
	               "<select id=sel onchange=\"var v=sel.value,f=v[0]=='1';if(v){ssid.value=v.slice(f?18:1);ap.value=f?v.slice(1,18):''}\">"
	               "<option value=''>");
	n=sapp(b,n,max, g_net_count ? "-- choose a network --" : "-- no networks found --");
	n=sapp(b,n,max,"</option>");
	/* every network once (all its access points), then the single access points */
	for (i=0; i<g_net_count; i++) { int c = net_group(i); if (c) n=net_option(b,n,max,i,c); }
	for (i=0; i<g_net_count; i++) {
		int j, c=0;
		for (j=0;j<g_net_count;j++) c += !strcmp(g_nets[j].ssid, g_nets[i].ssid);
		if (c > 1) n=net_option(b,n,max,i,0);
	}
	n=sapp(b,n,max,"</select>"
	               "<input id=ssid name=ssid placeholder='SSID' maxlength=32>"
	               "<input name=psk type=password placeholder='Password (blank = open)' maxlength=63>"
	               "<input id=ap name=ap placeholder='Fixed access point MAC (blank = automatic)' maxlength=17>"
	               "<button type=submit>Save &amp; Connect</button></form>"
	               "<p><a href='/rescan'>&#8635; Rescan networks</a> &middot; "
	               "<a href='/update'>Firmware update</a></p>");
	return n;
}

static int page_rescan(char *b, int max)
{
	int n=0;
	n=sapp(b,n,max,HDR_HTML);
	n=sapp(b,n,max,"<!doctype html><meta name=viewport content='width=device-width,initial-scale=1'>"
	               "<meta http-equiv=refresh content='9;url=/'><title>4Heat</title>"
	               "<style>body{font-family:system-ui,sans-serif;max-width:430px;margin:22px auto;"
	               "padding:0 16px;color:#222}h2{color:#c0392b}</style>");
	n=sapp(b,n,max,"<h2>Rescanning&hellip;</h2>"
	               "<p>Refreshing the network list. The setup Wi-Fi drops for a moment &mdash; "
	               "if your device doesn't rejoin <b>4Heat-Setup</b> automatically, reconnect to it. "
	               "This page reloads in a few seconds.</p>");
	return n;
}

static int page_saved(char *b, int max)
{
	int n=0;
	n=sapp(b,n,max,HDR_HTML);
	n=sapp(b,n,max,HEAD);
	n=sapp(b,n,max,"<h2>Saved</h2><p>Connecting to your network and rebooting&hellip;</p>"
	               "<p style='font-size:13px;color:#666'>If the password was wrong, "
	               "double-press reset to return to this setup page.</p>");
	return n;
}

/* identification text without leading zeros; only harmless characters */
static int info_app(char *b, int n, int max, int i)
{
	const char *t = stove_link_info(i);
	if (!*t) return sapp(b,n,max,"?");
	while (*t == '0' && t[1]) t++;
	for (; *t && n < max-1; t++)
		b[n++] = (*t>='0'&&*t<='9')||(*t>='A'&&*t<='Z')||(*t>='a'&&*t<='z')||*t=='.'||*t=='-'||*t=='/'||*t==':' ? *t : '_';
	b[n] = 0;
	return n;
}
static const char *const k_infos[BOARD_INFOS] = { "product", "version", "revision", "firmware", "date" };

static int page_status(char *b, int max)
{
	int n=0, i;
	n=sapp(b,n,max,HDR_HTML);
	n=sapp(b,n,max,HEAD);
	n=sapp(b,n,max,"<h2>4Heat module</h2>");
	if (!otapw_is_set()) n=sapp(b,n,max,"<p style='border:2px solid #c0392b;border-radius:7px;padding:9px'><b>Default password in use.</b> "
	                                    "Anyone in your network can change settings and firmware. <a href='/update'>Set your own</a></p>");
	n=sapp(b,n,max,"<p>Connected. IP: ");
	for (i=0;i<4;i++){ n=iapp(b,n,max,gIp[i]); if(i<3) n=sapp(b,n,max,"."); }
	n=sapp(b,n,max,"</p><p>Stove: ");
	if (g_link_state == LINK_SCAN) {
		n=sapp(b,n,max,"discovering datapoints, ");
		n=iapp(b,n,max,(int)((uint32_t)g_disc_done * 100u / (g_disc_total ? g_disc_total : 1)));
		n=sapp(b,n,max,"% (found ");
		n=iapp(b,n,max,(int)g_disc_hits);
		n=sapp(b,n,max,")");
	} else if (g_link_present) {
		n=sapp(b,n,max,"connected, ");
		n=iapp(b,n,max,(int)g_dp_count);
		n=sapp(b,n,max," datapoints");
	} else {
		n=sapp(b,n,max,"not answering (");
		n=iapp(b,n,max,(int)g_dp_count);
		n=sapp(b,n,max," datapoints remembered)");
	}
	if (*stove_link_info(0)) {
		n=sapp(b,n,max,"</p><p>Controller: ");
		if (stove_link_board() == BOARD_CLIMA600) n=sapp(b,n,max,"Clima600, ");
		for (i=0;i<BOARD_INFOS;i++) {
			if (i) n=sapp(b,n,max,", ");
			n=sapp(b,n,max,k_infos[i]); n=sapp(b,n,max," ");
			n=info_app(b,n,max,i);
		}
	}
	n=sapp(b,n,max,"</p><p>Home Assistant (ESPHome API): ");
	if (esphome_clients() > 0) { n=sapp(b,n,max,"connected ("); n=iapp(b,n,max,esphome_clients()); n=sapp(b,n,max,")"); }
	else if (!esphome_ready()) n=sapp(b,n,max,"waiting until the stove datapoints are discovered");
	else n=sapp(b,n,max,"ready, not connected");
	n=sapp(b,n,max,"</p><form method='POST' action='/stove-rescan'><button>Rediscover stove datapoints</button></form>"
	               "<p>Home Assistant: add the ESPHome integration by this IP.</p>"
	               "<p><a href='/datapoints'>All datapoints</a> &middot; <a href='/wifi'>Wi-Fi</a> &middot; <a href='/update'>Firmware update</a></p>");
	return n;
}

/* plain-text link diagnostics: state line, then "Lnnnnn=value" per datapoint */
static int page_stove_txt(char *b, int max)
{
	static const char *const st[] = { "wait", "ident", "scan", "poll", "watch", "probe" };
	int n=0, i;
	n=sapp(b,n,max,"HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\nConnection:close\r\n\r\nstate=");
	n=sapp(b,n,max,st[g_link_state <= LINK_PROBE ? g_link_state : 0]);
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
   A DPF_BITS datapoint is followed by "J30016.0;1;name;on;b" for each bit
   ("eb": this bit is offered to ESPHome; the e of J30016 itself means the byte).
   ";min;max;divisor" follow if known: range of a setting (raw), decimals.
   flags: e = offered to ESPHome, n = named by the user, =J30070 = repeats that one.
   Sent in pieces of one buffer each (c->list = next entry). First line:
   "#discovery running;IDs asked;of;user's selection;max. selection;entries". */
/* LIST_SHORT: "*J30256-30511" stands for rows that only repeat others; the page
   fills them in by the rule of ep_canon() / ep_value(). */
#define LIST_WORK 512u         /* rows looked at per piece: keeps the main loop going */
static int run_end(char *b, int n, int max, uint32_t key){ b[n++]='-'; n=iapp(b,n,max,(int)DP_ID(key)); b[n++]='\n'; return n; }
/* /probe.txt[?from=N]: "#running;done;total;entries;area;letters", then per entry
   "index;letter;first ID;last ID;answers;frame as text;frame in hex". With from=
   at most PROBE_CHUNK entries. */
#define PROBE_CHUNK 200
static int probe_fill(cli_t *c, char *b, int max)
{
	static const char hx[] = "0123456789ABCDEF";
	int n = 0, k;
	uint32_t cnt = probe_count(), i;
	if (c->lhead) {
		c->lhead = 0;
		n=sapp(b,n,max,"HTTP/1.0 200 OK\r\nContent-Type:text/plain;charset=utf-8\r\nCache-Control:no-store\r\nConnection:close\r\n\r\n#");
		n=iapp(b,n,max,g_probe_on); b[n++]=';';
		n=iapp(b,n,max,(int)g_probe_done); b[n++]=';';
		n=iapp(b,n,max,(int)g_probe_total); b[n++]=';';
		n=iapp(b,n,max,(int)cnt); b[n++]=';';
		n=iapp(b,n,max,(int)probe_area()); b[n++]=';';
		n=sapp(b,n,max,g_probe_letters); b[n++]=';';
		if (g_probe_to != PROBE_PATTERN) { n=iapp(b,n,max,(int)g_probe_from); b[n++]='-'; n=iapp(b,n,max,(int)g_probe_to); }
		b[n++]='\n';
	}
	for (; (uint32_t)c->list < cnt && c->list < c->lend && n < max - 90; c->list++) {
		probeent_t e = probe_get((uint32_t)c->list);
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
	i = (uint32_t)c->list;
	if (i >= cnt || c->list >= c->lend) c->list = -1;
	if (!n) b[n++] = '\n';
	return n;
}

static int list_fill(cli_t *c)
{
	char *b = c->buf;
	int max = sizeof(c->buf), n = 0;
	uint32_t cnt = scanlog_count(), tn = textlog_count(), end = (uint32_t)c->list + LIST_WORK;
	uint32_t run = 0;                         /* last key of the open range of repeats */
	if (c->lkind == LIST_WLOG) return wifilog_fill(b, max, &c->list);
	if (c->lkind == LIST_CHANGES) return ep_changes_fill(b, max, &c->list);
	if (c->lkind == LIST_PROBE) return probe_fill(c, b, max);
	if (c->list == 0 || c->lhead) {
		c->lhead = 0;
		n=sapp(b,n,max,"HTTP/1.0 200 OK\r\nContent-Type:text/plain;charset=utf-8\r\nConnection:close\r\n\r\n#");
		n=iapp(b,n,max,g_link_state==LINK_SCAN); b[n++]=';';
		n=iapp(b,n,max,g_disc_done); b[n++]=';';
		n=iapp(b,n,max,g_disc_total); b[n++]=';';
		n=iapp(b,n,max,stove_user_set()); b[n++]=';';
		n=iapp(b,n,max,DP_MAX); b[n++]=';';
		n=iapp(b,n,max,(int)(cnt + tn)); b[n++]='\n';
	}
	for (; (uint32_t)c->list < cnt && n < max-160 && (uint32_t)c->list < end; c->list++) {
		const scanent_t ent = scanlog_get((uint32_t)c->list), *e = &ent;
		const dpinfo_t *d = dpinfo_find(e->key);
		const char *txt = 0;
		uint32_t v = 0;
		const char *own = dpname_get(e->key);
		uint32_t canon = ep_canon(e->key);
		int k, num = ep_value(e, &v), dp = stove_find(e->key);
		if (c->lkind == LIST_SHORT && canon != e->key && num && !own && !d && dp < 0) {
			if (run && e->key == run + 1u) { run++; continue; }
			if (run) n = run_end(b,n,max,run);
			b[n++]='*'; b[n++]=DP_LETTER(e->key); n=iapp(b,n,max,(int)DP_ID(e->key));
			run = e->key;
			continue;
		}
		if (run) { n = run_end(b,n,max,run); run = 0; }
		if (d && (d->flags & DPF_BITS) && n > max-700) break;   /* 9 rows: next piece */
		b[n++] = DP_LETTER(e->key);
		n=iapp(b,n,max,(int)DP_ID(e->key)); b[n++]=';';
		if (num) n=iapp(b,n,max,(int)v);
		else for (k=0;k<12;k++) { char ch=e->val[k]; b[n++] = (ch>' ' && ch<0x7F && ch!=';') ? ch : '?'; }
		b[n++]=';';
		if (own) n=sapp(b,n,max,own);
		else if (d) n=sapp(b,n,max,d->name);
		b[n++]=';';
		if (d) {
			if (num && d->opts) txt = dpinfo_text(d, v);
			if (txt) n=sapp(b,n,max,txt);
			else if (num) {
				if (d->flags & DPF_CENTI) { uint32_t a = (int32_t)v < 0 ? 0u-v : v; if (a != v) b[n++]='-'; n=iapp(b,n,max,(int)(a/100u)); b[n++]='.'; b[n++]=(char)('0'+a/10u%10u); b[n++]=(char)('0'+a%10u); }
				else if (d->flags & DPF_DECI) { n=iapp(b,n,max,(int)(v/10u)); b[n++]='.'; b[n++]=(char)('0'+v%10u); }   /* never negative */
				else n=iapp(b,n,max,(int)v);
				if (d->unit) { b[n++]=' '; n=sapp(b,n,max,d->unit); }
			}
		}
		b[n++]=';';
		if (dp >= 0 && (!d || !(d->flags & DPF_BITS) || stove_bit_on(STOVE_BYTE))) b[n++]='e';
		if (own) b[n++]='n';
		if (canon != e->key) { b[n++]='='; b[n++]=DP_LETTER(canon); n=iapp(b,n,max,(int)DP_ID(canon)); }
		{
			int32_t lo, hi;
			int rg = DP_LETTER(e->key) == 'B' && dp_range(e->key, &lo, &hi), dv = !d ? 0 : d->flags & DPF_CENTI ? 100 : d->flags & DPF_DECI ? 10 : 0;
			if (rg || dv) {
				b[n++]=';'; if (rg) n=iapp(b,n,max,(int)lo);
				b[n++]=';'; if (rg) n=iapp(b,n,max,(int)hi);
				if (dv) { b[n++]=';'; n=iapp(b,n,max,dv); }
			}
		}
		b[n++]='\n';
		if (d && num && (d->flags & DPF_BITS)) for (k=0;k<8;k++) {
			b[n++] = DP_LETTER(e->key); n=iapp(b,n,max,(int)DP_ID(e->key));
			b[n++]='.'; b[n++]=(char)('0'+k); b[n++]=';'; b[n++]=(char)('0'+(v>>k&1u)); b[n++]=';';
			n=sapp(b,n,max,d->opts[k].text); n=sapp(b,n,max, v>>k&1u ? ";on;" : ";off;"); if (dp >= 0 && stove_bit_on(k)) b[n++]='e'; b[n++]='b'; b[n++]='\n';
		}
	}
	if (run) n = run_end(b,n,max,run);
	/* then the text answers of the identity letters (textlog.h): key;text;; */
	for (; (uint32_t)c->list >= cnt && (uint32_t)c->list < cnt + tn && n < max-40; c->list++) {
		scanent_t t = textlog_get((uint32_t)c->list - cnt);
		int k;
		b[n++] = DP_LETTER(t.key); n=iapp(b,n,max,(int)DP_ID(t.key)); b[n++]=';';
		for (k=0;k<12;k++) { char ch=t.val[k]; b[n++] = (ch>=' ' && ch<0x7F && ch!=';') ? ch : '?'; }
		b[n++]=';'; b[n++]=';'; b[n++]='\n';
	}
	if ((uint32_t)c->list >= cnt + tn) c->list = -1;  /* that was the last piece */
	if (!n) b[n++]='\n';                             /* list gone meanwhile: never send 0 bytes */
	return n;
}

/* Probe page (branch probe-scan): start, progress, answers. */
static const char PAGE_PROBE[] = HDR_HTML_S HEAD_S
"<style>body{max-width:1100px}table{width:100%;border-collapse:collapse;font-size:14px}td,th{padding:3px 6px;border-bottom:1px solid #ddd;text-align:left;vertical-align:top}\n"
"th{white-space:nowrap}td.h{font-family:monospace;font-size:12px;color:#555;word-break:break-all}.f{display:flex;gap:6px}.f button{background:#999}.f .on{background:#c0392b}small{color:#777}.x td{color:#c0392b}\n"
".v{cursor:pointer;color:#999;padding:0 4px}.v.on{color:#c0392b}#m{position:absolute;background:#fff;border:1px solid #999;border-radius:7px;padding:8px;width:250px;box-shadow:0 3px 12px #0004}\n"
"#m div{max-height:260px;overflow:auto}#m label{display:block;color:#222}#m label input{width:auto;margin:3px 6px 3px 0}#m .f button{padding:5px}#m p{margin:4px 0}</style>\n"
"<h2>Probe scan</h2><p><small>Test firmware: asks the letters below (never B or J: those write) with IDs PP000&ndash;PP009, PP = 00&ndash;99, or with every ID of a range (at most 5000), about 110 ms per ID.\n"
"Every frame that comes back is kept in the other firmware slot; the same answer for the following IDs is one row (first&ndash;last ID, count).\n"
"Red: not the usual answer (letter + 1 with the asked ID). <a href=/probe.txt>/probe.txt</a> as text.</small></p>\n"
"<p id=i>Loading&hellip;</p><div class=f><input id=l placeholder=Letters><input id=r placeholder='IDs, e.g. 10000-10255 (empty: PP000-PP009)'><input type=password id=pw placeholder='Upload password'><button class=on id=go>Start probe</button></div><p id=s></p>\n"
"<table><thead><tr><th>Query<span class=v>&#9662;</span><th>IDs<span class=v>&#9662;</span><th>Count<span class=v>&#9662;</span><th>Answer<span class=v>&#9662;</span><th>Answer ID<span class=v>&#9662;</span><th>Value<span class=v>&#9662;</span><th>Hex<span class=v>&#9662;</span><th>Kind<span class=v>&#9662;</span></thead><tbody id=t></tbody></table>\n"
"<p><a href='/datapoints'>Datapoints</a> &middot; <a href='/'>&larr; Back</a></p><div id=m hidden></div>\n"
"<script>\n"
"var $=x=>document.getElementById(x),R=[],S=[],X={},N=0,busy=0,lt=0;\n"
"function cv(r,c){return r[c]}\n"
"function parse(l){var p=l.split(';'),q=p[1],a=p[5]||'',f=p[2],e=p[3],u=a[0]==String.fromCharCode(q.charCodeAt(0)+1)&&a.slice(1,6)==e;\n"
"return [q+f,f==e?f:f+'\\u2013'+e,p[4],a[0]||'',a.slice(1,6),a.slice(6),p[6]||'',u?'usual':'other',+p[0]]}\n"
"function pass(r,w){for(var c in X)if(c!=w){var x=(r[c]||'').toLowerCase();if(!x.includes(X[c].q)||X[c].s.has(r[c])!=X[c].i)return 0}return 1}\n"
"function tr(r){var o=document.createElement('tr');r.slice(0,8).forEach((v,c)=>{var d=o.insertCell();d.textContent=v;if(c==6)d.className='h'});if(r[7]!='usual')o.className='x';return o}\n"
"function draw(){var b=$('t'),f=document.createDocumentFragment(),n=0;R.forEach(r=>{if(pass(r,-1)){f.append(tr(r));n++}});b.replaceChildren(f);info(n)}\n"
"function info(n){if(n==null)n=$('t').rows.length;$('i').textContent=(S[0]=='1'?'Running: '+S[1]+' of '+S[2]+' IDs asked, letters '+S[5]+(S[6]?', IDs '+S[6]:'')+'. ':'Not running'+(S[2]>0?' ('+S[1]+' of '+S[2]+' asked, letters '+S[5]+(S[6]?', IDs '+S[6]:'')+')':'')+'. ')+(N<S[3]?'Loading\\u2026 ':'')+n+' of '+R.length+' rows shown.'}\n"
"async function load(){if(busy)return;busy=1;try{for(;;){var from=Math.max(0,Math.min(N,(S[3]||0)-(S[0]=='1'?1:0))),x=await(await fetch('/probe.txt?from='+from,{signal:AbortSignal.timeout(8e3)})).text(),l=x.trim().split('\\n');\n"
"S=l.shift().slice(1).split(';');if(!$('l').value)$('l').value=S[5];if(!$('r').value&&S[6]&&!lt)$('r').value=S[6];if(+S[3]<R.length){R=[];N=0;continue}\n"
"var add=l.filter(y=>y.includes(';')).map(parse);add.forEach(r=>{R[r[8]]=r});N=Math.max(N,from+add.length);if(+S[3]<N)N=+S[3];\n"
"draw();if(N>=+S[3])break}}catch(e){$('s').textContent='Load failed: '+e.message}busy=0;clearTimeout(lt);lt=setTimeout(load,S[0]=='1'?5e3:6e4)}\n"
"function mark(){document.querySelectorAll('.v').forEach((e,c)=>e.classList.toggle('on',c in X))}\n"
"function menu(c,h){var m=$('m'),x=X[c]||{q:'',s:new Set(),i:0},E=(t,p,k)=>{var e=document.createElement(t);if(k)e.textContent=k;p.append(e);return e},t,b,l,\n"
"up=()=>{if(x.q||x.i||x.s.size)X[c]=x;else delete X[c];mark();draw()},\n"
"ls=()=>{var a=[...new Set(R.filter(r=>pass(r,c)).map(r=>r[c]))].filter(v=>(v||'').toLowerCase().includes(x.q)).sort((a,b)=>a.localeCompare(b,'en',{numeric:true}));l.replaceChildren();\n"
"a.slice(0,300).forEach(v=>{var g=E('label',l),k=E('input',g);k.type='checkbox';k.checked=x.s.has(v)==x.i;g.append(v||'(empty)');k.onchange=()=>{if(k.checked==x.i)x.s.add(v);else x.s.delete(v);up()}});if(a.length>300)E('small',l,(a.length-300)+' more: use the search')};\n"
"m.replaceChildren();t=E('input',m);t.placeholder='Contains';t.value=x.q;t.oninput=()=>{x.q=t.value.toLowerCase();ls();up()};b=E('p',m);b.className='f';\n"
"[['All',0],['None',1],['Clear',2]].forEach(k=>E('button',b,k[0]).onclick=()=>{x.i=k[1]&1;x.s.clear();if(k[1]>1)x.q=t.value='';ls();up()});l=E('div',m);ls();\n"
"var g=h.getBoundingClientRect();m.style.left=Math.min(g.left+scrollX,innerWidth-280)+'px';m.style.top=(g.bottom+scrollY)+'px';m.hidden=0;t.focus()}\n"
"document.querySelectorAll('.v').forEach((e,c)=>e.onclick=v=>{v.stopPropagation();if(!$('m').hidden&&$('m').c==c)return $('m').hidden=1;$('m').c=c;menu(c,e)});\n"
"document.onclick=e=>{if(!$('m').contains(e.target))$('m').hidden=1};\n"
"$('go').onclick=async()=>{if(S[0]=='1'&&!confirm('A probe is running. Start a new one? The answers so far are erased.'))return;if(S[0]!='1'&&+S[3]&&!confirm('Start a new probe? The '+S[3]+' rows shown are erased.'))return;\n"
"try{var r=await fetch('/probe-start',{method:'POST',headers:{'X-OTA-Password':$('pw').value,'X-Letters':$('l').value.toUpperCase().replace(/[^A-Z]/g,''),...($('r').value.trim()?{'X-Range':$('r').value.replace(/[^0-9-]/g,'')}:{})}});$('s').textContent=await r.text();if(r.ok){R=[];N=0;S=[];draw();setTimeout(load,1500)}}catch(e){$('s').textContent='Failed: '+e.message}};\n"
"load()\n"
"</script>\n";

/* Sent straight from flash (tx_start_p): too big for the buffer. */
static const char PAGE_DATAPOINTS[] = HDR_HTML_S HEAD_S
"<style>body{max-width:1050px}table{width:100%;border-collapse:collapse}td,th{padding:3px 6px;border-bottom:1px solid #ddd;text-align:left;vertical-align:top}"
"td input,th input{width:auto;margin:3px}.f{display:flex;gap:6px}.f button{background:#999}.f .on{background:#c0392b}.n{cursor:pointer;color:#c0392b}small{color:#777}"
"th{white-space:nowrap}.v{cursor:pointer;color:#999;padding:0 4px}.v.on{color:#c0392b}#m{position:absolute;background:#fff;border:1px solid #999;border-radius:7px;padding:8px;width:250px;box-shadow:0 3px 12px #0004}"
"#m div{max-height:260px;overflow:auto}#m label{display:block;color:#222}#m label input{width:auto;margin:3px 6px 3px 0}#m .f button{padding:5px}#m p{margin:4px 0}.ic{display:inline-block;width:20px;height:20px;padding:2px;margin:0 5px 0 0;background:none;color:#c0392b;cursor:pointer}.ic svg{width:20px;height:20px;fill:none;stroke:currentColor;stroke-width:2;stroke-linecap:round;stroke-linejoin:round;display:block}dialog{border:1px solid #999;border-radius:9px;max-width:560px;width:88%}#dt p{white-space:pre-line}#dt label{display:block;color:#222}#dt label input{width:auto;margin:3px 6px 3px 0}#dt div{max-height:50vh;overflow:auto}</style>"
"<h2>Datapoints</h2><p id=i>Loading&hellip;</p>"
"<div class=f><button id=sv class=on onclick=save()>Save ESPHome selection</button><button onclick=auto()>Automatic selection</button></div>"
"<div class=f><button id=bk onclick=bak()>Save all settings to a file</button><button id=rs onclick=\"K||$('fi').click()\">Restore settings from a file</button></div><input type=file id=fi accept=.txt hidden>"
"<p id=s></p><p id=fg class=n hidden onclick=forget()>Forget the password</p><dialog id=d><form method=dialog><div id=dt></div><div class=f><button class=on value=1 id=dy></button><button value=0>Cancel</button></div></form></dialog>"
"<table><thead><tr><th><input type=checkbox id=a title='Select all rows shown' onchange=mass()>ESP<th>ID<th>Name<th>Value<th>Access<th>Limits<th>Changes<th>Last values (times seen, since)</thead><tbody id=t></tbody></table><p><a href='/'>&larr; Back</a></p><div id=m hidden></div>"
"<script>var $=x=>document.getElementById(x),R=[],M={},P={},S=[],V={},Z=[],N=0,H=0,B=0,o,T,MS=x=>$('s').textContent=x;"   /* N entries received, H rows shown, Z repeats waiting for their value */
/* K: 1 = all settings are being read or written, 2 = stop it */
"var K=0,PW='',sl=t=>new Promise(f=>setTimeout(f,t)),el=(t,p,...k)=>{var e=Object.assign(document.createElement(t),p);e.append(...k);return e},tx=x=>el('p',{textContent:x});try{PW=localStorage.pw||''}catch(e){}"
"function dlg(y,...f){var d=$('d');$('dt').replaceChildren(...f);$('dy').textContent=y;d.returnValue='';d.showModal();return new Promise(k=>d.onclose=()=>k(d.returnValue=='1'))}"
"function forget(){PW='';try{localStorage.removeItem('pw')}catch(e){}$('fg').hidden=1}$('fg').hidden=!PW;"
/* POST with the password: asked for once, again if it is wrong; 0 = cancelled */
"async function au(u,b){var m='',i,c,x;for(;;){if(!PW){i=el('input',{type:'password',autofocus:true});c=el('input',{type:'checkbox'});if(!await dlg('OK',tx(m+'Upload password:'),i,el('label',{},c,'Remember in this browser'))||!i.value)return 0;PW=i.value;$('fg').hidden=0;if(c.checked)try{localStorage.pw=PW}catch(e){}}x=await ft(u,{method:'POST',headers:{'X-OTA-Password':PW},body:b});if(x.status!=401)return x;forget();m='Wrong password. '}}"
"async function post(u,b){try{var x=await au(u,b);if(!x)return false;MS(await x.text());return x.ok}catch(e){MS('Failed: '+e.message)}}"
"function ago(s){return s=='-'?'before':s<60?s+' s ago':s<3600?(s/60|0)+' min ago':(s/3600).toFixed(1)+' h ago'}"
"var esp=r=>r[4][0]=='e',want=r=>r[0]in P?P[r[0]]:esp(r);"
"function info(){var c=ids().size;$('i').textContent=(S[0]=='1'?'Discovery running: '+S[1]+' of '+S[2]+' IDs. ':N<S[5]?'Loading\u2026 ':'')+H+' of '+S[5]+' shown. '+Object.keys(M).length+' changed. ESPHome: '+c+' of max. '+S[4]+(S[3]=='1'?' (your selection)':' (automatic)');"
"$('sv').textContent='Save ESPHome selection'+(Object.keys(P).length?' ('+Object.keys(P).length+' edited)':'');var v=shown(),w=v.filter(want).length,a=$('a');a.checked=w&&(w==v.length||c>=S[4]);a.indeterminate=c&&!a.checked}"
"var shown=()=>R.filter(r=>r.t),id=r=>(r.p||r)[0],ids=()=>new Set(R.filter(want).map(id)),pick=(r,v)=>{if(v==esp(r))delete P[r[0]];else P[r[0]]=v};"
/* the box beside "ESP": on = the rows shown, as many as ESPHome can take; off =
   everything. The bits of a byte and the byte count as one endpoint: ids().
   (Not named all: in an onchange attribute that is document.all.) */
"function mass(){var v=$('a').checked,u=ids(),m=0;(v?shown():R).forEach(r=>{if(v&&!u.has(id(r))){if(u.size>=S[4])return m++;u.add(id(r))}pick(r,v);if(r.t)r.t.cells[0].firstChild.checked=v});"
"MS(!v?'Everything deselected, also rows not shown. Not saved yet.':m?'ESPHome can take '+S[4]+' endpoints at most: '+m+' of the rows shown were not selected.':'');info()}"
/* Column filters: X[column] = {q: text it must contain, s: set of values, i: 1 = only
   those in the set, 0 = all but those}. cv() = text of a column, w = filter to skip. */
"var fmt=(r,v)=>r[7]?(v/r[7]).toFixed(r[7]>10?2:1):v+'',lim=r=>r[6]?fmt(r,r[5])+' to '+fmt(r,r[6]):'';"
/* new raw value v for row r: number and unit */
"function setv(r,v){var f=fmt(r,r[1]);r[3]=(r[3]||'').startsWith(f)?fmt(r,v)+r[3].slice(f.length):'';r[1]=v+''}"
"async function op(r,w){if(K)return;var t=r[0]+(r[2]?' '+r[2]:''),v,d=+r[7]||1,u,x;if(w){u=(r[3]||'').startsWith(fmt(r,r[1]))?r[3].slice(fmt(r,r[1]).length):'';"
"v=prompt('Write '+t+'\\nNow: '+(r[3]||r[1])+'\\n'+(lim(r)?'Allowed: '+lim(r)+u:'Limits unknown'),fmt(r,r[1]));if(v===null)return;v=v.trim().replace(',','.');"
"if(!/^-?\\d+(\\.\\d+)?$/.test(v)||Math.abs(v*d-Math.round(v*d))>1e-6)return MS('Not written: not a valid number');v=Math.round(v*d);if(r[6]&&(v<+r[5]||v>+r[6]))return MS('Not written: allowed is '+lim(r)+u);"
"if(!confirm('Write to the controller?\\n\\n'+t+'\\nfrom '+(r[3]||r[1])+' to '+fmt(r,v)+u+(r[2].includes('(unconfirmed)')?'\\n\\nThe name of this setting is not confirmed: it could be another one.':r[6]?'':'\\n\\nMeaning and limits of this setting are unknown. A wrong value can disturb the heating.')))return}"
"MS((w?'Writing ':'Reading ')+t+'\u2026');try{x=await run(r,v);if(!x)return MS('Not written');"
"MS(t+': '+(x[1]=='1'?(w?'written, the controller now shows ':'')+(r[3]||r[1]):x[1]=='2'?'NOT accepted, the controller shows '+(r[3]||r[1]):'no answer'))}catch(e){MS('Failed: '+e.message)}}"
/* read r (no v) or write v: [ID, state, value] as /dp-op gives it, 0 = no password */
"var ft=(u,o)=>fetch(u,{signal:AbortSignal.timeout(8e3),...o});"   /* a request lost on weak Wi-Fi must not hang */
"async function run(r,v){var x=v==null?await ft('/dp-read?'+r[0]):await au('/dp-write',r[0]+' '+v),i;if(!x)return 0;if(!x.ok)throw Error(await x.text());for(i=0;i<150;i++){await sl(i?200:100);x=(await(await ft('/dp-op')).text()).split(';');if(x[0]!=r[0])throw Error('result not known');if(x[1]!='0')break}if(x[1]=='1'||x[1]=='2'){setv(r,x[2]);var o=r.t;if(o&&o.isConnected){H--;o.replaceWith(row(r))}R.filter(b=>b.p==r).forEach(b=>{b[1]=(r[1]>>b[0].split('.')[1]&1)+'';b[3]=b[1]>0?'on':'off';if(b.t&&b.t.isConnected)b.t.replaceWith(row(b))});info()}return x}"
/* the same for a list of [row, value]; each up to 6 times, stops at the first that fails */
"async function each(l,m,f){for(var i=0,n,x;i<l.length;i++){MS(m+' '+(i+1)+' of '+l.length+'\u2026');for(n=0;;){if(K>1)throw Error('stopped');x=1;try{x=await run(l[i][0],l[i][1]);if(!x)throw Error('no password');if(x[1]!='3')break;throw Error('no answer from '+l[i][0][0])}catch(e){if(++n>5||!x||K>1)throw e;await sl(500)}}f&&f(l[i],x)}}"
"async function bulk(f){if(K){K=2;return}K=1;$('bk').textContent='Stop';try{await f()}catch(e){MS('Failed: '+e.message)}K=0;$('bk').textContent='Save all settings to a file'}"
"var prod=async()=>((await(await fetch('/stove.txt')).text()).match(/product=(\\S+)/)||[])[1]||'?',full=()=>{if(S[0]!='0'||N<S[5])throw Error('wait until the list is complete')};"
/* file: "# 4Heat settings <product> <count> <date>", then "ID;raw value;name;shown value" */
"function bak(){return bulk(async()=>{full();var p=await prod(),l=R.filter(r=>r[0][0]=='B'&&!r[4].includes('=')).map(r=>[r]),d=new Date(),a;if(!l.length)throw Error('no settings');await each(l,'Reading setting');d=new Date(d-d.getTimezoneOffset()*6e4).toISOString().slice(0,16).replace('T','_').replace(':','');a=el('a',{download:'4heat_'+p.replace(/\\W/g,'')+'_'+d+'.txt',href:URL.createObjectURL(new Blob(['# 4Heat settings '+p+' '+l.length+' '+d+'\\n'+l.map(([r])=>[r[0],r[1],r[2],r[3]||r[1]].join(';')).join('\\n')+'\\n'],{type:'text/plain'}))});a.click();MS(l.length+' settings read from the controller and saved as '+a.download)})}"
/* restore: reads the settings of the file first, writes only those that differ */
"$('fi').onchange=()=>{var f=$('fi').files[0];if(f)bulk(async()=>{var l=(await f.text()).split(/\\r?\\n/),h=l.shift().match(/^# 4Heat settings (\\S+) (\\d+) /),p,w=new Map(),no=0,c,k,bad=[];$('fi').value='';full();if(!h)throw Error('this is no settings file');l.forEach(y=>{if(!y)return;var m=y.match(/^(B\\d{5});(-?\\d+);/);if(!m)throw Error('damaged line in the file: '+y.slice(0,40));w.set(m[1],+m[2])});if(w.size!=h[2])throw Error('the file is not complete');p=await prod();if(p=='?'||p!=h[1])throw Error('the file is from another controller ('+h[1]+', this one is '+p+')');l=R.filter(r=>w.has(r[0])).map(r=>[r]);no=w.size-l.length;await each(l,'Comparing setting');l=l.filter(([r])=>+r[1]!=w.get(r[0]));no=no?'\\n'+no+' settings of the file do not exist here.':'';if(!l.length)return MS('Nothing to restore: all settings are as in the file.'+no);k=l.map(([r])=>{var v=w.get(r[0]),q=r[6]?v>=+r[5]&&v<=+r[6]:v>=-32768&&v<=32767;c=el('input',{type:'checkbox',checked:q,disabled:!q});return[r,v,c,el('label',{},c,r[0]+' '+(r[2]||'(unknown setting)')+': '+(r[3]||r[1])+' \u2192 '+fmt(r,v)+(q?'':' (outside the limits)'))]});if(!await dlg('Write to the controller',tx(l.length+' settings differ from the file. Now \u2192 file. Untick what should stay as it is.'+no+(l.some(([r])=>!r[6])?'\\nThe meaning of unknown settings is not known; a wrong value can disturb the heating.':'')),el('div',{},...k.map(x=>x[3]))))return MS('Nothing written');k=k.filter(x=>x[2].checked);c=0;try{await each(k,'Writing setting',(x,y)=>{y[1]=='1'?c++:bad.push(x[0][0])})}catch(e){throw Error(e.message+'. '+c+' of '+k.length+' settings were written. Restore again to continue.')}MS(c+' of '+k.length+' settings written and read back.'+(bad.length?' NOT accepted by the controller: '+bad.join(', '):''))})};"
/* type of a row, for the filter of the ID column */
"var TY=['Parameter','Sensor','Output','Unknown value','Repeat'],ty=r=>TY[r[4].includes('=')?4:r[0][0]=='B'?0:r.p||r[0]=='J30016'&&R.some(b=>b.p==r)?2:r[2]?1:3];"
"var X={},cv=(r,c)=>{var m=r.p?0:M[r[0]];return c==0?want(r)?'on':'off':c==1?r[0]:c==2?r[2]:c==3?r[3]||r[1]:c==4?r.p?'':r[0][0]=='B'?'read/write':'read':c==5?lim(r):!m?'':c==6?m[0]:m.slice(1).map(v=>v.split(',')[0]).join(', ')};"
"function pass(r,w){var c,x;for(c in X)if(c!=w){x=cv(r,c);if(!x.toLowerCase().includes(X[c].q)||X[c].s.has(x)!=X[c].i||X[c].k.size&&!X[c].k.has(ty(r)))return 0}return 1}"
"function mark(){document.querySelectorAll('.v').forEach((e,c)=>e.classList.toggle('on',c in X))}"
"function menu(c,h){var m=$('m'),x=X[c]||{q:'',s:new Set(),i:0,k:new Set()},E=(t,p,k)=>{var e=document.createElement(t);if(k)e.textContent=k;p.append(e);return e},t,b,l,"
"up=()=>{if(x.q||x.i||x.s.size||x.k.size)X[c]=x;else delete X[c];mark();draw()},"
"ls=()=>{var a=[...new Set(R.filter(r=>pass(r,c)&&(!x.k.size||x.k.has(ty(r)))).map(r=>cv(r,c)))].filter(v=>v.toLowerCase().includes(x.q)).sort((a,b)=>a.localeCompare(b,'en',{numeric:true}));l.replaceChildren();"
"a.slice(0,300).forEach(v=>{var g=E('label',l),k=E('input',g);k.type='checkbox';k.checked=x.s.has(v)==x.i;g.append(v||'(empty)');k.onchange=()=>{if(k.checked==x.i)x.s.add(v);else x.s.delete(v);up()}});if(a.length>300)E('small',l,(a.length-300)+' more: use the search')};"
"m.replaceChildren();t=E('input',m);t.placeholder='Contains';t.value=x.q;t.oninput=()=>{x.q=t.value.toLowerCase();ls();up()};if(c==1){b=E('p',m,'Only these types:');TY.forEach(v=>{var g=E('label',b),k=E('input',g);k.type='checkbox';k.checked=x.k.has(v);g.append(v);k.onchange=()=>{x.k[k.checked?'add':'delete'](v);ls();up()}})}b=E('p',m);b.className='f';"
"[['All',0],['None',1],['Clear',2]].forEach(k=>E('button',b,k[0]).onclick=()=>{x.i=k[1]&1;x.s.clear();if(k[1]>1){x.q=t.value='';x.k.clear();m.querySelectorAll('p input').forEach(k=>k.checked=0)}ls();up()});l=E('div',m);ls();"
"m.hidden=0;var p=h.getBoundingClientRect();m.style.top=p.bottom+scrollY+'px';m.style.left=Math.max(4,Math.min(p.left,innerWidth-280))+scrollX+'px';m.c=c;t.focus()}"
"document.querySelectorAll('th').forEach((h,c)=>{var e=document.createElement('span');e.className='v';e.textContent='\u25BE';e.title='Filter';h.append(e);e.onclick=()=>{if(!$('m').hidden&&$('m').c==c)$('m').hidden=1;else menu(c,h)}});"
"onmousedown=e=>{if(!e.target.closest('#m,.v'))$('m').hidden=1};onkeydown=e=>{if(e.key=='Escape')$('m').hidden=1};"
"var IC=[['Read now','M20 11a8 8 0 1 0-2 6M20 4v7h-7'],['Write','M4 20l1-5L16 4l4 4L9 19zM14 6l4 4']].map(k=>{var b=el('button',{className:'ic',title:k[0]});b.innerHTML='<svg viewBox=\"0 0 24 24\"><path d=\"'+k[1]+'\"/></svg>';b.setAttribute('aria-label',k[0]);return b});"
"function row(r){var c=M[(r.p||r)[0]];r.t=0;if(!pass(r))return '';if(r.p)c=0;else H++;"
"var o=r.t=document.createElement('tr'),k=document.createElement('input'),e,a=x=>{e=o.insertCell();e.textContent=x;return e};"
"k.type='checkbox';k.checked=want(r);k.onchange=()=>{pick(r,k.checked);info()};a('');e.append(k);"
"a(r[0]);var m=r[4].split('=')[1];if(m){var z=document.createElement('small');z.textContent=' = '+m;e.append(z)}"
"a(r[2]||'(name)');if(!r.p){e.className='n';e.onclick=()=>name(r)}a(r[3]||r[1]);a('');if(!r.p)IC.forEach((k,w)=>{if(w&&r[0][0]!='B')return;var y=k.cloneNode(true);y.onclick=()=>op(r,w);e.append(y)});a(lim(r));a(c?c[0]:'');"
"a(c?c.slice(1).map(v=>{v=v.split(',');return v[0]+' ('+v[1]+'x, '+ago(v[2])+')'}).join(', '):'');return o}"
"function draw(){H=0;var f=document.createDocumentFragment();R.forEach(r=>f.append(row(r)));$('t').replaceChildren(f);info()}"
"function name(r){var x=prompt('Name for '+r[0]+' (empty = default)',r[2]);if(x!==null)post('/dp-name',r[0]+' '+x).then(k=>{if(k)load(1)})}"
"async function save(){var k=Object.keys(P).sort((a,b)=>P[a]-P[b]),n=ids().size,i;if(!k.length)return MS('Nothing edited');"   /* removals first */
"if(n<1||n>S[4])return MS('Not saved: '+n+' endpoints selected, 1 to '+S[4]+' are possible');"
"if(k.length>150)k.splice(150,0,k.shift());"   /* two requests: never remove all in the first */
"for(i=0;i<k.length;i+=150)if(!await post('/dp-select',k.slice(i,i+150).map(x=>{var b=x[7];return(b?P[x]?b:'abcdefgh'[b]:P[x]?'+':'-')+x.slice(0,6)}).join(''))){if(i)load(1);return}P={};load(1)}"
"function auto(){if(confirm('Let the module choose the endpoints for ESPHome?'))post('/dp-select','auto').then(o=>{if(o){P={};load(1)}})}"
/* calls cb with the complete lines as they arrive; a cut last line is dropped */
"async function get(u,cb){var d=(await fetch(u)).body.getReader(),t=new TextDecoder(),b='',x,l;do{x=await d.read();b+=t.decode(x.value||new Uint8Array(),{stream:!x.done});l=b.split('\\n');b=l.pop();cb(l)}while(!x.done)}"
"function clear(){R=[];V={};Z=[];N=0}"
"function chg(l){var z=!Object.keys(X).length;M={};l.forEach(y=>{y=y.split(';');M[y[0]]=y.slice(1)});"
"R.forEach(r=>{if(r.p){r[1]=(r.p[1]>>r[0].split('.')[1]&1)+'';r[3]=r[1]>0?'on':'off'}else{var c=M[r[0]],v=c&&c[1].split(',')[0];if(!c)return;if(v!=r[1])setv(r,v)}"
"var t=r.t;if(z&&t){r.p||H--;t.replaceWith(row(r))}});z?info():draw()}"
/* rows of the short list; quiet = the old table stays until all is there */
"function fill(l,quiet){var n=R.length,f=document.createDocumentFragment();l.forEach(y=>{if(!y)return;if(y[0]!='*'){y=y.split(';');if(y[0].includes('.'))y.p=o;else V[y[0]]=y[1],o=y,N++;R.push(y);return}"
"var a=y.slice(2).split('-'),i=+a[0],r;for(;i<=a[1];i++,N++){r=[y[1]+i,'','','','=J'+(30000+i%10000%256)];R.push(r);Z.push([r,i])}});"
"Z=Z.filter(z=>{var v=V[z[0][4].slice(1)],r=z[0];if(v==null)return 1;r[1]=z[1]<3e4&&v<0?+v+65536+'':z[1]<4e4?v:z[1]<5e4?(+v).toString(2):v*100+'';if(!quiet&&r.t)r.t.cells[3].textContent=r[1]});"
"if(!quiet){for(;n<R.length;n++)f.append(row(R[n]));$('t').append(f);info()}}"
/* the list from entry N on (all = again from the start), then the changes */
"async function load(all){if(B){if(all)B=2;return}B=1;clearTimeout(T);var was=S[0],quiet=0,again,k,h;try{if(all){quiet=R.length;clear()}"
"do{again=0;k=N;h=1;await get('/datapoints.txt?short&from='+N,l=>{if(h&&l.length){h=0;S=l.shift().slice(1).split(';');"
"if(+S[5]<N){clear();quiet=0;again=1;$('t').replaceChildren();H=0}}if(!again)fill(l,quiet)});"   /* shorter: a new discovery */
"if(S[0]=='1')was='1';else if(was=='1'){was=0;quiet=1;clear();again=1}else if(N<S[5]&&N>k)again=1}while(again);"   /* finished: once more with the repeats; or cut off: go on */
"if(quiet)draw();if(S[0]!='1'){k=[];await get('/changes.txt',l=>k.push(...l));chg(k.slice(1))}"
"}catch(e){if(quiet)draw();$('i').textContent='Failed: '+e.message+'. Trying again\u2026'}all=B==2;B=0;T=setTimeout(tick,all?0:S[0]=='1'||N<S[5]||!S[0]?3e3:3e4,all)}"
"function tick(all){if(document.hidden)T=setTimeout(tick,3e3,all);else load(all)}"
"load()</script>";

static const char *op_text(int q)
{
	return q == 0 ? RESP("200 OK", "Started") : q == -1 ? RESP("409 Conflict", "Busy: another value is being read or written") :
	       q == -3 ? RESP("409 Conflict", "Not written: this is a measured value, not a setting") :
	       RESP("409 Conflict", "Not possible: unknown ID, or a discovery is running");
}

/* POST /dp-write "B20039 12" (raw value), POST /dp-name "J30070 name" and POST /dp-select "+J30070-B20005..." or "auto" */
static int dp_edit(cli_t *c, int he, int name)
{
	const char *pw, *b = c->buf + he, *r;
	int n = c->blen - he, k, cl = hdr_int(c->buf, he, "Content-Length");
	uint32_t key;
	int pn = hdr_str(c->buf, he, "X-OTA-Password", &pw);
	if (!otapw_check(pw, pn)) r = RESP("401 Unauthorized", "Refused: wrong or missing upload password");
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
	else if (name) {
		if (cl < 7 || b[6] != ' ' || !stove_parse_key(b, &key)) r = 0;
		else {
			k = dpname_set(key, b + 7, cl - 7);
			if (!k) esphome_renamed();
			r = !k ? RESP("200 OK", "Name saved") : k == -2 ? RESP("409 Conflict", "All 128 places for names are used") :
			    RESP("400 Bad Request", "Not saved: at most 32 characters (umlauts count twice), no ;");
		}
		if (!r) r = RESP("400 Bad Request", "Bad request");
	} else if (cl == 4 && !strncmp(b, "auto", 4))
		r = stove_link_autoselect() ? RESP("200 OK", "Chosen automatically") : RESP("409 Conflict", "Not now: wait for the discovery");
	else {
		k = stove_select(b, cl);
		r = !k ? RESP("200 OK", "Selection saved. Home Assistant reconnects.") :
		    k == -2 ? RESP("409 Conflict", "Not saved: more than 128 endpoints") :
		    k == -3 ? RESP("409 Conflict", "Not saved: keep at least one endpoint") :
		              RESP("400 Bad Request", "Not saved: unknown endpoint, or a discovery is running");
	}
	return resp_put(c->buf, sizeof(c->buf), r);
}

static int page_update(char *b, int max)
{
	int n=0;
	n=sapp(b,n,max,HDR_HTML);
	n=sapp(b,n,max,HEAD);
	if (!otapw_is_set()) n=sapp(b,n,max,"<p><b>The password is still the default " OTAPW_DEFAULT ".</b> Anyone in your network can use it: set your own below.</p>");
	else if (gAp) n=sapp(b,n,max,"<p>Forgot the password? Just set a new one here.</p>");
	n=sapp(b,n,max,ota_http_page());
	return n;
}

/* Changing the password needs the current one, except in setup mode, which
   needs access to the module (double-press reset): that is the way back in. */
static int set_password(cli_t *c, int he)
{
	const char *pw, *nw, *r;
	int pn = hdr_str(c->buf, he, "X-OTA-Password", &pw);
	int nn = hdr_str(c->buf, he, "X-OTA-New", &nw);
	if (!gAp && !otapw_check(pw, pn))
		r = RESP("401 Unauthorized", "Refused: enter the current password in the upload password field");
	else if (!otapw_set(nw, nn))
		r = RESP("400 Bad Request", "Not saved: use 8-32 letters, digits or symbols, no spaces");
	else
		r = RESP("200 OK", "Password saved");
	return resp_put(c->buf, sizeof(c->buf), r);
}

/* "#connected mac;dBm;dns ok;fixed mac or auto;ssid", then one line per access
   point found: "mac;channel;dBm;open;ssid" */
static int page_networks(char *b, int max)
{
	uint8_t pin[6];
	int n=0, i;
	n=sapp(b,n,max,"HTTP/1.0 200 OK\r\nContent-Type:text/plain;charset=utf-8\r\nConnection:close\r\n\r\n#");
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

static int page_netlist(char *b, int max)
{
	int n=0;
	n=sapp(b,n,max,HDR_HTML);
	n=sapp(b,n,max,HEAD);
	/* one selectable row per access point of our network plus "Automatic" for all */
	n=sapp(b,n,max,"<style>table{width:100%;font-size:14px}td{padding:3px;border-bottom:1px solid #ddd}td input{width:auto}</style>"
	               "<h2>Wi-Fi</h2><p id=i></p><table id=t></table>"
	               "<input type=password id=p placeholder='Upload password'><button onclick=v()>Save &amp; restart</button><p id=s></p>"
	               "<div id=l></div><p><a href='/'>&larr; Back</a></p><script src=/wifilog.js defer></script><script>var $=x=>document.getElementById(x),C;"
	               "function w(k,a){var o=$('t').insertRow(),c=o.insertCell();if(k){var r=document.createElement('input');r.type='radio';r.name='a';r.value=k;r.checked=k==C[3];c.append(r)}"
	               "a.forEach(x=>o.insertCell().textContent=x)}"
	               "function v(){var a=document.querySelector('[name=a]:checked');if(a)fetch('/wifi-ap',{method:'POST',headers:{'X-OTA-Password':$('p').value,'X-AP':a.value}}).then(r=>r.text()).then(x=>$('s').textContent=x)}"
	               "fetch('/networks.txt').then(r=>r.text()).then(x=>{var l=x.trim().split('\\n').map(y=>y.split(';')),g={};C=l.shift();"
	               "$('i').textContent='Connected to '+C[0].slice(1)+', '+C[1]+' dBm, DNS '+(C[2]=='1'?'ok':'no answer');"
	               "l.sort((a,b)=>b[2]-a[2]).forEach(r=>{var s=r.slice(4).join(';');(g[s]=g[s]||[]).push(r)});"
	               "var m=C.slice(4).join(';');g[m]=g[m]||[];"
	               "Object.keys(g).sort((a,b)=>(b==m)-(a==m)).forEach(s=>{var q=g[s],u=s==m;"
	               "if(u||q[1])w(u&&'auto',[s+' - Automatic',q.length+' APs',q[0]?q[0][2]+' dBm':'']);"
	               "q.forEach(r=>w(u&&r[0],[s,r[0]+' ch '+r[1],r[2]+' dBm']))})})</script>");
	return n;
}

/* fills <div id=l> of /wifi with the log */
static int page_wifilog_js(char *b, int max)
{
	int n=0;
	n=sapp(b,n,max,"HTTP/1.0 200 OK\r\nContent-Type:text/javascript;charset=utf-8\r\nConnection:close\r\n\r\n");
	n=sapp(b,n,max,"(()=>{var L=document.getElementById('l'),N=0,D=a=>new Date(Date.now()-a*1e3).toLocaleString([],{weekday:'short',hour:'2-digit',minute:'2-digit',second:'2-digit'});"
	               "function T(h,R,z){var e=document.createElement('h3'),t=document.createElement('table'),m;e.textContent=h;L.append(e,t);"
	               "R.slice(0,z).forEach(r=>{var o=t.insertRow();r.forEach(x=>o.insertCell().textContent=x)});"
	               "if(R.length>z){m=document.createElement('p');m.innerHTML='<a href=/wifilog.txt>All '+(R.length)+' entries</a>';L.append(m)}}"
	               "function go(){fetch('/wifilog.txt').then(r=>r.text()).then(x=>{var l=x.trim().split('\\n').map(y=>y.split(';'));L.textContent='';"
	               "T('Wi-Fi log',l.filter(r=>r[0]=='E').map(r=>[D(r[1]),r.slice(2).join(';')]),20);"
	               "T('Connection, every 2 min',[['From','Signal (dBm)','Router pings','Web requests']].concat(l.filter(r=>r[0]=='S').map(r=>"
	               "[D(r[1]),r[3]=='0'?'-':r[2]==r[3]?r[2]:r[2]+' to '+r[3],r[4]+' ok'+(r[5]>0?', '+r[5]+' lost':''),r[7]==r[8]?r[7]:r[7]+', '+r[8]+' answered'])),31)"
	               "}).catch(e=>{if(N++<2)setTimeout(go,2e3);else L.textContent='Log failed: '+e.message})}go()})()");
	return n;
}

static int set_ap(cli_t *c, int he)
{
	const char *pw, *ap, *r;
	uint8_t mac[6];
	int pn = hdr_str(c->buf, he, "X-OTA-Password", &pw);
	int an = hdr_str(c->buf, he, "X-AP", &ap);
	int aut = an == 4 && !strncmp(ap, "auto", 4);
	if (!otapw_check(pw, pn)) r = RESP("401 Unauthorized", "Refused: wrong or missing upload password");
	else if (portal_ota_busy()) r = RESP("409 Conflict", "Refused: an upload is running");
	else if (!aut && !mac_parse(ap, an, mac)) r = RESP("400 Bad Request", "Not a MAC address");
	else {
		join_pin_set(aut ? 0 : mac);
		c->reboot_after = WLR_SETTINGS;
		r = RESP("200 OK", "Saved, restarting. Back in ~15 s.");
	}
	return resp_put(c->buf, sizeof(c->buf), r);
}

/* ---------- request dispatch ---------- */
static void handle_request(cli_t *c)
{
	int he = find_hdr_end(c->buf, c->blen);
	int n;
	c->buf[c->blen < (int)sizeof(c->buf) ? c->blen : (int)sizeof(c->buf)-1] = 0;

	if (gAp && !strncmp(c->buf, "POST /save", 10)) {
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
			n = page_saved(c->buf, sizeof(c->buf));
			c->reboot_after = WLR_SETTINGS;
		} else {
			n = page_setup(c->buf, sizeof(c->buf));
		}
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
	} else if (!gAp && !strncmp(c->buf, "POST /stove-rescan", 18)) {
		stove_link_rescan();
		n = page_status(c->buf, sizeof(c->buf));
	} else if (!strncmp(c->buf, "GET /stove.txt", 14)) {
		n = page_stove_txt(c->buf, sizeof(c->buf));
	} else if (!strncmp(c->buf, "GET /datapoints.txt?short", 25)) {
		c->list = 0; c->lkind = LIST_SHORT; c->lhead = 1;
		if (!strncmp(c->buf + 25, "&from=", 6)) {      /* go on at this entry */
			const char *p = c->buf + 31;
			while (*p >= '0' && *p <= '9' && c->list < 100000) c->list = c->list * 10 + (*p++ - '0');
		}
		n = list_fill(c);
	} else if (!strncmp(c->buf, "GET /datapoints.txt", 19)) {
		c->list = 0;
		n = list_fill(c);
	} else if (!strncmp(c->buf, "GET /probe.txt", 14)) {
		c->list = 0; c->lkind = LIST_PROBE; c->lhead = 1; c->lend = 0x7FFFFFFF;
		if (!strncmp(c->buf + 14, "?from=", 6)) {      /* one chunk from this entry */
			const char *p = c->buf + 20;
			while (*p >= '0' && *p <= '9' && c->list < 100000) c->list = c->list * 10 + (*p++ - '0');
			c->lend = c->list + PROBE_CHUNK;
		}
		n = list_fill(c);
	} else if (!strncmp(c->buf, "GET /probe", 10)) {
		tx_start_p(c, PAGE_PROBE, sizeof(PAGE_PROBE) - 1);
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
		n = resp_put(c->buf, sizeof(c->buf), !otapw_check(pw, pn) ? RESP("401 Unauthorized", "Refused: wrong or missing upload password")
		             : (k = ln > 0 ? stove_link_probe(l, ln, rg[0], rg[1]) : stove_link_probe(PROBE_DEFAULT, sizeof(PROBE_DEFAULT) - 1, rg[0], rg[1])) > 0 ? RESP("200 OK", "Probe started")
		             : k < 0 ? RESP("400 Bad Request", "Letters: only " PROBE_ALLOWED " (B and J write); range: from-to, at most 5000 IDs") : RESP("409 Conflict", "Busy: discovery, probe or upload running"));
	} else if (!strncmp(c->buf, "GET /changes.txt", 16)) {
		c->list = 0; c->lkind = LIST_CHANGES;
		n = list_fill(c);
	} else if (!strncmp(c->buf, "GET /datapoints", 15)) {
		tx_start_p(c, PAGE_DATAPOINTS, sizeof(PAGE_DATAPOINTS) - 1);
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
	} else if (!gAp && !strncmp(c->buf, "POST /dp-name ", 14)) {
		n = dp_edit(c, he, 1);
	} else if (!gAp && !strncmp(c->buf, "POST /dp-select ", 16)) {
		n = dp_edit(c, he, 0);
	} else if (!gAp && !strncmp(c->buf, "POST /wifi-ap ", 14)) {
		n = set_ap(c, he);
	} else if (!strncmp(c->buf, "GET /networks.txt", 17)) {
		n = page_networks(c->buf, sizeof(c->buf));
	} else if (!strncmp(c->buf, "GET /wifilog.txt", 16)) {
		c->list = 0; c->lkind = LIST_WLOG;
		n = list_fill(c);
	} else if (!strncmp(c->buf, "GET /wifilog.js", 15)) {
		n = page_wifilog_js(c->buf, sizeof(c->buf));
	} else if (!gAp && !strncmp(c->buf, "GET /wifi", 9)) {
		n = page_netlist(c->buf, sizeof(c->buf));
	} else if (!strncmp(c->buf, "GET /update", 11)) {
		n = page_update(c->buf, sizeof(c->buf));
	} else if (gAp && !strncmp(c->buf, "GET /rescan", 11)) {
		n = page_rescan(c->buf, sizeof(c->buf));
		c->rescan_after = 1;
	} else {
		n = gAp ? page_setup(c->buf, sizeof(c->buf)) : page_status(c->buf, sizeof(c->buf));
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
int portal_listening(void) { return gHttpOk; }

void portal_start(uint8_t ap_mode, uint32_t own_ip_le)
{
	struct sockaddr_in a;
	int i;
	gAp = ap_mode;
	gIp[0]=own_ip_le&0xff; gIp[1]=(own_ip_le>>8)&0xff; gIp[2]=(own_ip_le>>16)&0xff; gIp[3]=(own_ip_le>>24)&0xff;
	for (i=0;i<NCLI;i++) gCli[i].used=0;

	memset(&a,0,sizeof(a));
	a.sin_family=AF_INET; a.sin_addr.s_addr=0;

	gHttp = socket(AF_INET, SOCK_STREAM, 0);
	gHttpOk = gHttp >= 0 ? 0 : -1;
	if (gHttp >= 0) { a.sin_port=_htons(80); bind(gHttp,(struct sockaddr*)&a,sizeof(a)); }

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
	int i;
	gHttpOk = 0;
	for (i=0;i<NCLI;i++) if (gCli[i].used){ close(gCli[i].s); gCli[i].used=0; }
	if (gHttp>=0){ close(gHttp); gHttp=-1; }
	if (gDns >=0){ close(gDns);  gDns =-1; }
}
