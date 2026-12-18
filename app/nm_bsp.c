/* Bare-metal nm_bsp for SAMD21G18A on the SAMW25 module.
   Full-driver variant: accurate SysTick delays + polled WINC IRQ (PB09). */
#include "common/include/nm_common.h"
#include "bsp/include/nm_bsp.h"
#include "samd21_regs.h"

extern void delay_ms(uint32_t ms);          /* startup.c */

static tpfNmBspIsr gpfIsr = 0;
static volatile uint8 gIrqEnabled = 0;

static void init_pins(void)
{
	/* RESET_N=PA27, CHIP_EN=PA28 -> outputs low */
	PA_PINCFG(27) = 0;
	PA_PINCFG(28) = 0;
	PA_DIRSET = PIN_RESET_BIT | PIN_CHIP_EN_BIT;
	PA_OUTCLR = PIN_RESET_BIT | PIN_CHIP_EN_BIT;
	/* WAKE=PB08 -> output high */
	PB_DIRSET = PIN_WAKE_BIT;
	PB_OUTSET = PIN_WAKE_BIT;
	/* IRQ=PB09 -> input (active low, driven by WINC) */
	PB_DIRCLR = PIN_IRQ_BIT;
	PB_PINCFG(9) = PINCFG_INEN;
}

sint8 nm_bsp_init(void)
{
	gpfIsr = 0; gIrqEnabled = 0;
	init_pins();
	return M2M_SUCCESS;
}

sint8 nm_bsp_deinit(void){ return M2M_SUCCESS; }

void nm_bsp_reset(void)
{
	PA_OUTCLR = PIN_CHIP_EN_BIT;
	PA_OUTCLR = PIN_RESET_BIT;
	nm_bsp_sleep(1);
	PA_OUTSET = PIN_CHIP_EN_BIT;
	nm_bsp_sleep(10);
	PA_OUTSET = PIN_RESET_BIT;
	nm_bsp_sleep(10);
}

void nm_bsp_sleep(uint32 u32TimeMsec){ if (u32TimeMsec) delay_ms(u32TimeMsec); }

void nm_bsp_register_isr(tpfNmBspIsr pfIsr){ gpfIsr = pfIsr; gIrqEnabled = 1; }
void nm_bsp_interrupt_ctrl(uint8 u8Enable){ gIrqEnabled = u8Enable; }

/* Called from the main loop: if the WINC has asserted IRQ (PB09 low),
   invoke the driver's ISR so m2m_wifi_handle_events() will drain it. */
void winc_irq_poll(void)
{
	if (gpfIsr && gIrqEnabled && !(PB_IN & PIN_IRQ_BIT))
		gpfIsr();
}
