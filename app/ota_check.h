#ifndef OTA_CHECK_H
#define OTA_CHECK_H
#include <stdint.h>
#include "flash_map.h"

#define RAM_BASE 0x20000000u
#define RAM_END  0x20008000u     /* 32 KiB */

/* Can an image of len bytes starting with these two vectors run at APP_BASE?
   Catches wrong files and builds linked for another address. */
static inline int ota_image_ok(uint32_t msp, uint32_t rst, uint32_t len)
{
	if (len < 0x100u || len > APP_MAX) return 0;
	if (msp <= RAM_BASE || msp > RAM_END || (msp & 7u)) return 0;
	return (rst & 1u) && rst >= APP_BASE + 8u && rst < APP_BASE + len;
}

#endif
