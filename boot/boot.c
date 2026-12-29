/* Bootloader @0x0000 for the SAMW25 custom firmware.
   - Starts the firmware in BOOT0 or BOOT1, as the record in slot.h says.
   - Goes to the other slot after 5 presses of the reset button, or when a new
     firmware hung 3 times before it had run for a minute. No waiting time: the
     running app clears the counters.
   - Blinks all three LEDs fast for 10 s when another slot than before starts.
   - A firmware staged the way it was done up to 1.11.0 (OTA_PENDING) is copied
     to BOOT0 first. No WINC. */
#include <stdint.h>
#include "flash_map.h"
#include "cfg.h"
#include "nvm.h"
#include "slot.h"
#include "samd21_regs.h"

#define SCB_VTOR   (*(volatile uint32_t *)0xE000ED08)
#define NOINIT     ((volatile uint32_t *)0x20007F00)      /* of the app: double reset etc. */

extern uint32_t __stack_top;
void Reset_Handler(void);
static void Default_Handler(void) { for (;;) {} }

__attribute__((section(".vectors"), used))
void (* const g_vec[])(void) = {
	(void(*)(void))&__stack_top,
	Reset_Handler,
	Default_Handler, Default_Handler, 0,0,0, (void(*)(void))BOOT_MARK4, 0,0,0,
	Default_Handler, 0,0, Default_Handler, Default_Handler
};

static inline void start_app(uint32_t msp, uint32_t rst)
{
	__asm volatile ("msr msp, %0\n\t bx %1\n" :: "r"(msp), "r"(rst));
}

static void apply_ota(void)
{
	cfg_t c;
	slotrec_t r;
	const uint8_t *s = (const uint8_t *)STAGE_BASE;
	if (!cfg_load(&c)) return;
	if (!(c.flags & CFG_FLAG_OTA_PENDING)) return;
	if (c.staged_len == 0 || c.staged_len > APP_MAX) {
		c.flags &= ~CFG_FLAG_OTA_PENDING; cfg_save(&c); return;
	}
	if (crc32(s, c.staged_len) != c.staged_crc) s = (const uint8_t *)STAGE_OLD;   /* app up to 1.10.4 */
	if (crc32(s, c.staged_len) == c.staged_crc) {
		nvm_program(APP_BASE, s, c.staged_len);
		slot_load(&r);
		r.active = r.trial = r.valid = 0;       /* BOOT1 holds a build for BOOT0 */
		slot_save(&r);
	}
	/* Clear the flag regardless (avoid a boot loop); a bad copy is then caught
	   by the app-validity check below. */
	c.flags &= ~CFG_FLAG_OTA_PENDING;
	cfg_save(&c);
}

/* Does the slot start with a stack pointer and an entry of its own? */
static int startable(int i)
{
	const uint32_t *vt = (const uint32_t *)SLOT_ADDR(i);
	return (vt[0] & 0xFFF00000u) == 0x20000000u && (vt[1] & 1u) &&
	       vt[1] >= SLOT_ADDR(i) && vt[1] < SLOT_ADDR(i) + APP_MAX;
}

/* Other slot wanted? Only if what is there is complete. */
static void go_back(slotrec_t *r)
{
	int o = !r->active, i, hung = r->trial && BC.crashes >= BC_CRASHES;
	if (BC.presses < BC_PRESSES && !hung) return;
	BC.presses = 0; BC.crashes = 0;
	if (!(r->valid & (1u << o)) || !startable(o) ||
	    crc32((const uint8_t *)SLOT_ADDR(o), APP_MAX) != r->crc[o]) return;
	if (hung) r->valid &= (uint8_t)~(1u << r->active);      /* 5 presses must not start it again */
	r->active = (uint8_t)o; r->trial = 0;
	slot_save(r);
	for (i = 0; i < 16; i++) NOINIT[i] = 0;          /* these presses do not mean setup mode */
}

/* All three LEDs (PA05-07, on = low) at 8 Hz for 10 s, then off as after a reset. */
static void blink(void)
{
	const uint32_t leds = 7u << 5;
	int n;
	PA_OUTSET = leds;
	PA_DIRSET = leds;
	SYST_RVR = 500000u - 1u;                        /* 62.5 ms at 8 MHz */
	SYST_CVR = 0;
	SYST_CSR = SYST_CSR_ENABLE | SYST_CSR_CLKSOURCE;
	for (n = 0; n < 160; n++) {
		if (n & 1) PA_OUTSET = leds; else PA_OUTCLR = leds;
		while (!(SYST_CSR & SYST_CSR_COUNTFLAG)) { }
	}
	SYST_CSR = 0;
	PA_DIRCLR = leds;
}

void Reset_Handler(void)
{
	const uint32_t *vt;
	slotrec_t r;
	uint8_t why = PM_RCAUSE;
	int i;

	SYSCTRL_OSC8M &= ~(0x3u << 8);                  /* 8 MHz, as the app does first */
	nvm_init();
	if (BC.magic != BC_MAGIC || !(why & (PM_RCAUSE_EXT | PM_RCAUSE_WDT | PM_RCAUSE_SYST))) {
		BC.magic = BC_MAGIC; BC.presses = 0; BC.crashes = 0; BC.last = 2;      /* power-up */
	}
	if (why & PM_RCAUSE_EXT) BC.presses++;
	if (why & PM_RCAUSE_WDT) BC.crashes++;

	apply_ota();
	slot_load(&r);
	go_back(&r);

	i = r.active;
	if (!startable(i)) i = !i;
	if (startable(i)) {
		int moved = BC.last < 2 && BC.last != (uint32_t)i;
		BC.last = (uint32_t)i;                  /* first: a press while it blinks just starts the firmware */
		if (moved) blink();
		vt = (const uint32_t *)SLOT_ADDR(i);
		SCB_VTOR = SLOT_ADDR(i);
		start_app(vt[0], vt[1]);
	}
	for (;;) {}   /* no valid app -> wait for SWD recovery */
}
