#include "wififind.h"
#include "driver/include/m2m_wifi.h"

#define RUN_MS   300000u             /* 5 min */
#define POLL_MS  500u
#define HIST     4                   /* 4 x 500 ms = the value 2 s before */
#define SPAN     15                  /* dB below the best: blue dark */

static uint32_t s_start, s_poll, s_now;
static uint8_t  s_on, s_n;           /* s_n: samples so far */
static int16_t  s_avg, s_best;       /* dBm x 16 */
static int16_t  s_hist[HIST];
static int8_t   s_trend;
static uint8_t  s_hpos, s_conn;

void wififind_start(uint32_t ms) { s_on = 1; s_start = s_poll = s_now = ms; s_n = 0; s_trend = 0; }
void wififind_stop(void) { s_on = 0; }

int wififind_left(void)
{
	if (!s_on) return 0;
	uint32_t e = s_now - s_start;
	return e >= RUN_MS ? 0 : (int)((RUN_MS - e + 999u) / 1000u);
}

void wififind_tick(uint32_t ms, int connected)
{
	s_now = ms;
	if (!s_on) return;
	if (ms - s_start >= RUN_MS) { s_on = 0; return; }
	s_conn = (uint8_t)connected;
	if (!connected) { s_trend = 0; return; }
	if (ms - s_poll >= POLL_MS) { s_poll = ms; m2m_wifi_req_curr_rssi(); }   /* -> wififind_rssi() */
}

void wififind_rssi(int8_t r)
{
	if (!s_on || r >= 0) return;
	int16_t v = (int16_t)(r * 16), d;
	if (!s_n) { s_avg = s_best = v; for (d = 0; d < HIST; d++) s_hist[d] = v; }
	else s_avg = (int16_t)(s_avg + (v - s_avg) / 4);          /* smoothing */
	if (s_n < 255) s_n++;
	if (s_avg > s_best) s_best = s_avg;
	d = (int16_t)(s_avg - s_hist[s_hpos]);                      /* against 2 s before */
	s_hist[s_hpos] = s_avg; s_hpos = (uint8_t)((s_hpos + 1) % HIST);
	s_trend = d >= 16 ? 1 : d <= -16 ? -1 : 0;
}

int wififind_leds(uint8_t *blue, uint8_t *green, uint8_t *red)
{
	if (!wififind_left()) return 0;
	*green = *red = 0;
	if (!s_conn || !s_n) { *blue = (uint8_t)((s_now / 125u) & 1u ? 100 : 0); return 1; }   /* no signal yet */
	int below = (s_best - s_avg) / 16;                          /* whole dB below the best */
	*blue = below >= SPAN ? 0 : (uint8_t)(100 - below * 100 / SPAN);
	if (s_trend > 0) *green = 100; else if (s_trend < 0) *red = 100;
	return 1;
}

static int ia(char *b, int n, int max, int v)
{
	char t[8]; int k = 0; unsigned u = v < 0 ? (unsigned)-v : (unsigned)v;
	if (v < 0 && n < max - 1) b[n++] = '-';
	do { t[k++] = (char)('0' + u % 10u); u /= 10u; } while (u && k < 8);
	while (k && n < max - 1) b[n++] = t[--k];
	return n;
}

int wififind_text(char *b, int max)
{
	int n = ia(b, 0, max, wififind_left()), ok = s_conn && s_n;
	b[n++] = ';'; n = ia(b, n, max, ok ? (s_avg - 8) / 16 : 0);
	b[n++] = ';'; n = ia(b, n, max, ok ? (s_best - 8) / 16 : 0);     /* rounded */
	b[n++] = ';'; n = ia(b, n, max, ok ? s_trend : 0);
	return n;
}
