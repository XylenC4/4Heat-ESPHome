/* Bootloader @0x0000 for the SAMW25 custom firmware.
   - If config has OTA_PENDING and the staged image CRC checks out, copy
     staging -> app, then clear the flag (power-fail safe: a bad/interrupted
     upload is simply not applied).
   - Validate the app at APP_BASE and jump. No WINC, no clocks. */
#include <stdint.h>
#include "flash_map.h"
#include "cfg.h"
#include "nvm.h"

#define FLASH_END  0x00040000u
#define SCB_VTOR   (*(volatile uint32_t *)0xE000ED08)

extern uint32_t __stack_top;
void Reset_Handler(void);
static void Default_Handler(void) { for (;;) {} }

__attribute__((section(".vectors"), used))
void (* const g_vec[])(void) = {
	(void(*)(void))&__stack_top,
	Reset_Handler,
	Default_Handler, Default_Handler, 0,0,0,0,0,0,0,
	Default_Handler, 0,0, Default_Handler, Default_Handler
};

static inline void start_app(uint32_t msp, uint32_t rst)
{
	__asm volatile ("msr msp, %0\n\t bx %1\n" :: "r"(msp), "r"(rst));
}

static void apply_ota(void)
{
	cfg_t c;
	if (!cfg_load(&c)) return;
	if (!(c.flags & CFG_FLAG_OTA_PENDING)) return;
	if (c.staged_len == 0 || c.staged_len > APP_MAX) {
		c.flags &= ~CFG_FLAG_OTA_PENDING; cfg_save(&c); return;
	}
	if (crc32((const uint8_t *)STAGE_BASE, c.staged_len) == c.staged_crc) {
		nvm_init();
		nvm_program(APP_BASE, (const uint8_t *)STAGE_BASE, c.staged_len);
	}
	/* Clear the flag regardless (avoid a boot loop); a bad copy is then caught
	   by the app-validity check below. */
	c.flags &= ~CFG_FLAG_OTA_PENDING;
	cfg_save(&c);
}

void Reset_Handler(void)
{
	const uint32_t *vt;
	uint32_t msp, rst;

	apply_ota();

	vt = (const uint32_t *)APP_BASE;
	msp = vt[0]; rst = vt[1];
	if ((msp & 0xFFF00000u) == 0x20000000u &&
	    rst >= APP_BASE && rst < FLASH_END && (rst & 1u)) {
		SCB_VTOR = APP_BASE;
		start_app(msp, rst);
	}
	for (;;) {}   /* no valid app -> wait for SWD recovery */
}
