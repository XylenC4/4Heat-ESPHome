#include "samd21_regs.h"
#include "wdt.h"

/* Clock the WDT from OSCULP32K (always on) via GCLK generator 2, divided by 32
   -> ~1024 Hz. Period 8192 cycles -> ~8 s timeout. */
void wdt_init(void)
{
	PM_APBAMASK |= PM_APBAMASK_WDT;

	/* GCLK gen2 = OSCULP32K / 32  (DIVSEL=1 -> 2^(DIV+1) = 2^5 = 32) */
	GCLK_GENDIV  = 2u | (4u << 8);
	GCLK_GENCTRL = 2u | (GCLK_SRC_OSCULP32K << 8) | (1u << 16) | (1u << 20);
	while (GCLK_STATUS & GCLK_SYNCBUSY_BIT) { }

	/* route gen2 to the WDT peripheral channel */
	GCLK_CLKCTRL = GCLK_ID_WDT | (2u << 8) | (1u << 14);
	while (GCLK_STATUS & GCLK_SYNCBUSY_BIT) { }

	/* disable, set period, enable (normal mode, no window) */
	WDT_CTRL = 0;
	while (WDT_STATUS & WDT_SYNCBUSY) { }
	WDT_CONFIG = WDT_PER_8192;
	WDT_CTRL = WDT_CTRL_ENABLE;
	while (WDT_STATUS & WDT_SYNCBUSY) { }
}

void wdt_kick(void)
{
	if (!(WDT_STATUS & WDT_SYNCBUSY))
		WDT_CLEAR = WDT_CLEAR_KEY;
}
