#include "led.h"
#include "samd21_regs.h"
#include "dbg.h"
#include "nvm.h"
#include "flash_map.h"
#include "esphome_api.h"
#include "stove_link.h"
#include "stove.h"
#include "dpinfo.h"
#include "wififind.h"

#define PWM_PER     999u             /* 8 MHz / 1000 = 8 kHz, no visible flicker */
#define LEDCFG_MAGIC 0x3144454Cu     /* "LED1" */
#define SAVE_DELAY  10000u

enum { RED, GREEN, BLUE, NLED };
/* timer and compare channel per LED */
static const uint32_t k_tcc[NLED] = { TCC0_BASE, TCC1_BASE, TCC1_BASE };
static const uint8_t  k_ch[NLED]  = { 1, 0, 1 };

static uint8_t  s_pct = 100;
static uint32_t s_duty;              /* compare value for "on" at the current brightness */
static uint32_t s_cur[NLED];         /* what is in each CC register now */
static uint8_t  s_save_pending;
static uint32_t s_changed_at, s_now;

typedef struct { uint32_t magic; uint32_t pct; uint32_t crc; } ledcfg_t;

static void calc_duty(void)
{
	/* perceived brightness ~ square of the duty cycle */
	s_duty = ((uint32_t)s_pct * s_pct * (PWM_PER + 1u)) / 10000u;
	if (s_pct && !s_duty) s_duty = 1;
}

static void tcc_init(uint32_t b, uint32_t inven)
{
	TCC_CTRLA(b) = TCC_CTRLA_SWRST;
	while (TCC_SYNCBUSY(b) & 1u) { }
	TCC_DRVCTRL(b) = inven;          /* invert: LEDs are active-low */
	TCC_WAVE(b) = TCC_WAVE_NPWM;
	while (TCC_SYNCBUSY(b) & (1u << 6)) { }
	TCC_PER(b) = PWM_PER;
	while (TCC_SYNCBUSY(b) & (1u << 7)) { }
	TCC_CTRLA(b) = TCC_CTRLA_ENABLE; /* prescaler 1 */
	while (TCC_SYNCBUSY(b) & 2u) { }
}

void led_init(void)
{
	const ledcfg_t *c = (const ledcfg_t *)LEDCFG_BASE;
	if (c->magic == LEDCFG_MAGIC && c->pct <= 100u &&
	    crc32((const uint8_t *)c, 8) == c->crc) s_pct = (uint8_t)c->pct;
	calc_duty();

	PA_OUTSET = (1u << 5) | (1u << 6) | (1u << 7);   /* off while the timers start */
	PA_DIRSET = (1u << 5) | (1u << 6) | (1u << 7);
	PM_APBCMASK |= PM_APBCMASK_TCC0 | PM_APBCMASK_TCC1;
	GCLK_CLKCTRL = (uint16_t)(GCLK_ID_TCC0_TCC1 | (0u << 8) | (1u << 14));   /* GCLK0 8 MHz */
	while (GCLK_STATUS & GCLK_SYNCBUSY_BIT) { }
	tcc_init(TCC0_BASE, TCC_DRVCTRL_INVEN(1));
	tcc_init(TCC1_BASE, TCC_DRVCTRL_INVEN(0) | TCC_DRVCTRL_INVEN(1));

	/* hand the pins to the timers: PA05 odd (PMUX2 high), PA06 even + PA07 odd (PMUX3) */
	PA_PMUX(2) = (uint8_t)((PA_PMUX(2) & 0x0F) | (PA_PMUX_FUNC_E << 4));
	PA_PMUX(3) = (uint8_t)(PA_PMUX_FUNC_E | (PA_PMUX_FUNC_E << 4));
	PA_PINCFG(5) = PINCFG_PMUXEN; PA_PINCFG(6) = PINCFG_PMUXEN; PA_PINCFG(7) = PINCFG_PMUXEN;
}

static void put(int led, int on)
{
	uint32_t v = on ? s_duty : 0u;
	if (v == s_cur[led]) return;
	s_cur[led] = v;
	TCC_CC(k_tcc[led], k_ch[led]) = v;
	while (TCC_SYNCBUSY(k_tcc[led]) & (1u << (8 + k_ch[led]))) { }
}

/* level 0..100 on the full scale (the Wi-Fi finder), not the brightness setting */
static void put_lvl(int led, uint8_t pct)
{
	uint32_t v = ((uint32_t)pct * pct * (PWM_PER + 1u)) / 10000u;
	if (v == s_cur[led]) return;
	s_cur[led] = v;
	TCC_CC(k_tcc[led], k_ch[led]) = v;
	while (TCC_SYNCBUSY(k_tcc[led]) & (1u << (8 + k_ch[led]))) { }
}

uint8_t led_brightness(void) { return s_pct; }

void led_set_brightness(uint8_t pct)
{
	if (pct > 100u) pct = 100u;
	if (pct == s_pct) return;
	s_pct = pct;
	calc_duty();
	s_cur[RED] = s_cur[GREEN] = s_cur[BLUE] = 0xFFFFFFFFu;   /* force re-write */
	s_save_pending = 1; s_changed_at = s_now;
}

static void save(void)
{
	ledcfg_t c;
	c.magic = LEDCFG_MAGIC; c.pct = s_pct;
	c.crc = crc32((const uint8_t *)&c, 8);
	nvm_program(LEDCFG_BASE, (const uint8_t *)&c, sizeof(c));
	mb_log("led: brightness saved");
}

/* stove reports an error code, or is in safety stop / blocked */
static int stove_alarm(void)
{
	if (stove_link_readonly()) return 0;             /* no stove: other meanings */
	int e = stove_find(DP_KEY('J', DPID_ERROR)), s = stove_find(DP_KEY('J', DPID_STATE));
	if (e >= 0 && g_dp[e].valid && g_dp[e].val != 0) return 1;
	if (s >= 0 && g_dp[s].valid && (g_dp[s].val == 8 || g_dp[s].val == 9)) return 1;
	return 0;
}

void led_tick(uint32_t ms)
{
	uint8_t b, g, r;
	s_now = ms;
	if (s_save_pending && ms - s_changed_at >= SAVE_DELAY) { s_save_pending = 0; save(); }
	if (wififind_leds(&b, &g, &r)) { put_lvl(BLUE, b); put_lvl(GREEN, g); put_lvl(RED, r); return; }
	switch (MB.state) {                      /* Wi-Fi state machine (main.c) */
	case 5:  put(BLUE, 1); break;                        /* connected, got IP */
	case 4:  put(BLUE, (ms / 125u) & 1u); break;         /* connecting: 4 Hz  */
	case 3:  put(BLUE, (ms / 500u) & 1u); break;         /* setup hotspot: 1 Hz */
	default: put(BLUE, 0); break;
	}
	put(GREEN, esphome_clients() > 0);
	put(RED, !g_link_present ? 1 : stove_alarm() ? (ms / 500u) & 1u : 0);
}
