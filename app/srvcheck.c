/* Server check.

   After a Wi-Fi drop the module is often connected again within 2 s and opens
   its servers at once, while the chip may still be closing the old ones. A
   server whose bind or listen failed stayed dead, and so did one that died
   without any Wi-Fi event: the router kept answering pings, so the link check
   saw nothing, and Home Assistant got no values for hours (found in the
   Wi-Fi log). Now:

   - a server refused (2 s later) or not listening 10 s after it was opened:
     close both and open them again; SRV_TRIES times, then restart the module;
   - Home Assistant was connected since power-up and nothing came from it for
     HA_SILENT_MS (it asks the module every 20 s): restart. If it does not come
     back, the next restart waits twice as long, up to HA_SILENT_MAX: no restart
     loop while Home Assistant itself is down. The time counts only while
     the module is connected and lets Home Assistant in. */
#include <stdint.h>
#include "srvcheck.h"
#include "portal.h"
#include "esphome_api.h"
#include "wifilog.h"
#include "dbg.h"
#include "samd21_regs.h"

#define SRV_WAIT_MS   10000u            /* no answer from the chip */
#define SRV_RETRY_MS  2000u             /* refused: let the chip close the old ones first */
#define SRV_TRIES     3u
#define HA_SILENT_MS  300000u            /* 5 min */
#define HA_SILENT_MAX (HA_SILENT_MS << 4) /* 80 min */
#define SC_MAGIC      0x4B484353u        /* "SCHK" */

extern void reboot(void);
extern void net_restart_servers(void);   /* main.c */

/* Survives a restart (not a power cut): Home Assistant was connected, and how
   often the module restarted since it last heard from it. */
static struct { uint32_t magic, armed, restarts; } g_sc __attribute__((section(".noinit")));

static uint32_t s_started, s_heard;
static uint8_t  s_tries, s_open;

static void restart(const char *why, uint8_t code)
{
	mb_log(why);
	wifilog_ev(WL_REBOOT, 0, 0, code);
	reboot();
}

void srv_check_init(void)
{
	if (g_sc.magic != SC_MAGIC || (PM_RCAUSE & (PM_RCAUSE_POR | PM_RCAUSE_BOD12 | PM_RCAUSE_BOD33))) {
		g_sc.magic = SC_MAGIC;            /* power-up: wait until Home Assistant comes */
		g_sc.armed = 0;
		g_sc.restarts = 0;
	}
	s_heard = 0;
}

void srv_check_started(uint32_t ms)
{
	s_started = ms ? ms : 1;
	s_open = 0;
	s_heard = ms;                         /* fresh servers: Home Assistant gets the full time */
}

void srv_check_ha(uint32_t ms)
{
	s_heard = ms;
	g_sc.armed = 1;
	g_sc.restarts = 0;
}

void srv_check_tick(uint32_t ms)
{
	uint32_t limit;
	if (s_started && !s_open) {
		int p = portal_listening(), a = esphome_listening();
		if (p > 0 && a > 0) {
			s_open = 1;
			s_tries = 0;
		} else if (ms - s_started >= ((p < 0 || a < 0) ? SRV_RETRY_MS : SRV_WAIT_MS)) {
			if (++s_tries > SRV_TRIES)
				restart("servers do not open, restarting", WLR_SERVERS);
			mb_log(p > 0 ? "esphome server did not open, again" : "web server did not open, again");
			net_restart_servers();        /* calls srv_check_started() */
		}
	}
	if (!g_sc.armed) return;
	if (!esphome_ready()) { s_heard = ms; return; }   /* refuses Home Assistant anyway */
	limit = g_sc.restarts < 4u ? HA_SILENT_MS << g_sc.restarts : HA_SILENT_MAX;
	if (ms - s_heard >= limit) {          /* s_heard = 0 after a restart: counts from there */
		g_sc.restarts++;
		restart("nothing from Home Assistant, restarting", WLR_HA_SILENT);
	}
}
