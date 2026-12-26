/* Wi-Fi link health check.

   The WINC can drop off the network without telling us: after the core was
   halted by a debugger for a few minutes the module stopped answering, but
   no "link down" event came, so the firmware never reconnected. This pings
   the gateway (the WINC does the ICMP itself) and reboots the module when
   the link is gone:

   - every PING_MS while connected, ping the gateway;
   - a ping that times out, fails, or gets no callback by the next round is
     a miss; MISS_LIMIT misses in a row -> reboot;
   - the chip refuses to take the ping command: try again every REFUSED_MS;
     REFUSED_LIMIT refusals in a row -> reboot. After a connection flood
     while the core was stopped the chip has no buffer left for any command:
     it still accepts connections by itself, but our servers can't answer.
     Single refusals are normal under load;
   - after the link was confirmed once, no IP for NO_IP_MS -> reboot.

   The check arms only after the first successful ping, so a gateway that
   ignores pings (or a WINC firmware without ping) never causes reboots.
   A reboot (SYSRESETREQ, ~5 s back online) is used instead of reconnecting
   because the servers are not built to be restarted on a new link.

   Debug mailbox: MB.link (0x20007C94) = reboots by this check since
   power-up << 16 | armed << 15 | misses. */
#include <stdint.h>
#include "socket/include/socket.h"
#include "socket/include/m2m_socket_host_if.h"  /* PING_ERR_* */
#include "linkcheck.h"
#include "wifilog.h"
#include "dbg.h"
#include "samd21_regs.h"

#define PING_MS     30000u
#define MISS_LIMIT  3u            /* ~90 s without a reply */
#define REFUSED_MS     2000u
#define REFUSED_LIMIT  5u         /* ~10 s without the chip taking a command */
#define NO_IP_MS    300000u       /* 5 min without an IP after it worked */
#define LC_MAGIC    0x4C4E4B43u   /* "LNKC" */

extern void reboot(void);

/* Survives a reboot (not a power cycle): how often this check rebooted. */
static struct { uint32_t magic, reboots; } g_lc __attribute__((section(".noinit")));

static uint32_t g_gw;             /* gateway, little-endian bytes */
static uint8_t  g_up;             /* STA has an IP */
static uint8_t  g_armed;          /* a ping succeeded since boot */
static uint8_t  g_pending;        /* ping sent, no callback yet */
static uint8_t  g_miss;
static uint8_t  g_refused;        /* ping commands refused in a row */
static uint32_t g_last_ping, g_down_since;

static void lc_show(void)
{
	MB.link = (g_lc.reboots << 16) | ((uint32_t)g_armed << 15) | g_miss;
}

static void lc_reboot(const char *why, uint8_t code)
{
	mb_log(why);
	wifilog_ev(WL_REBOOT, 0, 0, code);
	g_lc.reboots++;
	lc_show();
	reboot();
}

static void ping_cb(uint32 ip, uint32 rtt, uint8 err)
{
	(void)ip;
	wifilog_ping(err == PING_ERR_SUCCESS, rtt);
	g_pending = 0;
	if (err == PING_ERR_SUCCESS) {
		if (!g_armed) mb_log("link check: gateway answers, armed");
		if (g_miss) wifilog_ev(WL_PING_BACK, 0, 0, 0);
		g_armed = 1;
		g_miss = 0;
	} else {
		g_miss++;
		wifilog_ev(WL_PING_LOST, 0, 0, g_miss);
	}
	lc_show();
}

void link_check_init(void)
{
	if (g_lc.magic != LC_MAGIC || !(PM_RCAUSE & PM_RCAUSE_SYST)) {
		g_lc.magic = LC_MAGIC;            /* power-up, pin or watchdog reset */
		g_lc.reboots = 0;
	} else if (g_lc.reboots) {
		mb_log("link check: rebooted after link loss");
	}
	lc_show();
}

void link_check_up(uint32_t gw_le)
{
	g_gw = gw_le;
	g_up = 1;
	g_miss = 0;
	g_pending = 0;
	g_refused = 0;
	g_last_ping = 0;
	lc_show();
}

void link_check_tick(uint32_t ms)
{
	if (MB.state != 5) {                  /* no IP (connecting or setup AP) */
		if (g_up) { g_up = 0; g_down_since = ms; }
		if (g_armed && ms - g_down_since >= NO_IP_MS)
			lc_reboot("link check: no IP for 5 min, rebooting", WLR_NO_IP);
		return;
	}
	if (!g_up || !g_gw) return;
	if (g_last_ping && ms - g_last_ping < (g_refused ? REFUSED_MS : PING_MS)) return;
	if (g_pending) {                      /* last round never came back */
		g_pending = 0;
		g_miss++;
		wifilog_ping(0, 0);
		wifilog_ev(WL_PING_LOST, 0, 0, g_miss);
	}
	if (g_armed && g_miss >= MISS_LIMIT)
		lc_reboot("link check: gateway gone, rebooting", WLR_GATEWAY);
	g_last_ping = ms ? ms : 1;
	g_pending = 1;
	if (m2m_ping_req(g_gw, 64, ping_cb) != SOCK_ERR_NO_ERROR) {
		g_pending = 0;
		wifilog_ev(WL_REFUSED, 0, 0, 0);
		if (++g_refused >= REFUSED_LIMIT)
			lc_reboot("link check: Wi-Fi chip refuses commands, rebooting", WLR_REFUSED);
	} else {
		g_refused = 0;
	}
	lc_show();
}
