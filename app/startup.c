/* Flash-resident startup for SAMD21G18A: vector table @0x0000, data/bss init,
   polled SysTick millisecond timing. No CMSIS. */
#include <stdint.h>
#include "samd21_regs.h"
#include "flash_map.h"

extern uint32_t __data_load, __data_start, __data_end, __bss_start, __bss_end;
extern uint32_t __stack_top;
extern int main(void);

void Reset_Handler(void);
void Default_Handler(void){ for(;;){} }
void SERCOM4_Handler(void) __attribute__((weak, alias("Default_Handler")));   /* stove link */

/* Core exception vectors + peripheral IRQs up to SERCOM4 (the only one enabled). */
__attribute__((section(".vectors"), used))
void (* const g_vectors[])(void) = {
	(void(*)(void))&__stack_top,  /* 0  initial MSP */
	Reset_Handler,                /* 1  reset       */
	Default_Handler,              /* 2  NMI         */
	Default_Handler,              /* 3  HardFault   */
	0,0,0, (void(*)(void))FILE_MARK, 0,0,0,   /* 4-10 reserved  */
	Default_Handler,              /* 11 SVC         */
	0,0,                          /* 12-13 reserved */
	Default_Handler,              /* 14 PendSV      */
	Default_Handler,              /* 15 SysTick     */
	Default_Handler, Default_Handler, Default_Handler, Default_Handler,   /* 16-19 PM SYSCTRL WDT RTC   */
	Default_Handler, Default_Handler, Default_Handler, Default_Handler,   /* 20-23 EIC NVMCTRL DMAC USB */
	Default_Handler, Default_Handler, Default_Handler, Default_Handler,   /* 24-27 EVSYS SERCOM0-2      */
	Default_Handler,              /* 28 SERCOM3     */
	SERCOM4_Handler,              /* 29 SERCOM4 = IRQ 13 */
};

static void systick_init_8mhz(void)
{
	/* OSC8M -> 8 MHz (PRESC=0) so timing is known before the driver runs. */
	SYSCTRL_OSC8M &= ~(0x3u << 8);
	SYST_RVR = 8000u - 1u;        /* 1 ms at 8 MHz */
	SYST_CVR = 0;
	SYST_CSR = SYST_CSR_ENABLE | SYST_CSR_CLKSOURCE;
}

void delay_ms(uint32_t ms)
{
	(void)SYST_CSR;               /* clear any pending COUNTFLAG */
	while (ms--) {
		while (!(SYST_CSR & SYST_CSR_COUNTFLAG))
			;
	}
}

#define AIRCR (*(volatile uint32_t *)0xE000ED0C)
void reboot(void)
{
	AIRCR = 0x05FA0004u;     /* SYSRESETREQ */
	for (;;) {}
}

#define SCB_VTOR (*(volatile uint32_t *)0xE000ED08)
void Reset_Handler(void)
{
	uint32_t *src = &__data_load, *dst = &__data_start;
	SCB_VTOR = (uint32_t)g_vectors;        /* works at any flash base */
	while (dst < &__data_end) *dst++ = *src++;
	for (dst = &__bss_start; dst < &__bss_end; ) *dst++ = 0;
	systick_init_8mhz();
	main();
	for(;;){}
}
