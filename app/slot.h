#ifndef SLOT_H
#define SLOT_H
#include <stdint.h>
#include "flash_map.h"

/* Two firmware slots, shared by the bootloader and the app. The record says
   which one starts. It has two rows written in turn: a power cut while one is
   written leaves the other. */
typedef struct {
	uint32_t magic, seq;
	uint8_t  active;            /* 0 = BOOT0, 1 = BOOT1 */
	uint8_t  valid;             /* bit per slot: may be started, crc[] is right */
	uint8_t  trial;             /* new, has not run for a minute yet */
	uint8_t  pad;
	uint32_t crc[2];            /* crc32 over the whole slot */
	uint32_t check;
} slotrec_t;

#ifdef BOOTLOADER
#define SLOT_ADDR(i) ((i) ? STAGE_BASE : APP_BASE)
#else                           /* the app may run under an older bootloader */
uint32_t ota_slot_addr(int i);
uint32_t ota_slot_max(void);
#define SLOT_ADDR(i) ota_slot_addr(i)
#endif

/* Resets counted by the bootloader, cleared by the app once it runs. In RAM that
   survives a reset (not a power cut), above the app's .noinit. */
#define BC_MAGIC 0x32544E42u
typedef struct { uint32_t magic, presses, crashes, last; } bootcnt_t;   /* last: slot started before, 2 = power-up */
#define BC (*(volatile bootcnt_t *)0x20007FE0u)
#define BC_PRESSES 5u           /* reset button, each within 10 s of the start: other slot */
#define BC_CRASHES 3u           /* watchdog resets of a new firmware: other slot */

void slot_load(slotrec_t *r);   /* no record yet: BOOT0 */
void slot_save(slotrec_t *r);

#endif
