/* Shared flash layout for the SAMW25 custom firmware (SAMD21, 256 KiB). */
#ifndef FLASH_MAP_H
#define FLASH_MAP_H

/* Stage 1 (standalone): app is linked at 0x0000 and this bootloader region is
   unused. Stage 5 will move the app to APP_BASE and put the bootloader at 0.  */
#define BOOT_BASE     0x00000000u
#define BOOT_SIZE     0x00002000u          /* 8 KiB  */
#define APP_BASE      0x00002000u
#define APP_MAX       0x0001C000u          /* 112 KiB */
#define DPNAME_BASE   0x0001E000u          /* 8 KiB: names given to endpoints */
#define STAGE_BASE    0x00020000u          /* OTA staging ~120 KiB */
#define STAGE_MAX     0x0001E000u
#define CONFIG_BASE   0x0003E000u          /* 8 KiB config */
#define CONFIG_SIZE   0x00002000u
/* NOTE: this module's NVM user row sets EEPROM=2, which reserves the LAST 4 KiB
   (0x3F000-0x3FFFF) for EEPROM emulation: row erase from the app does not work
   there. Keep all our flash data in 0x3E000-0x3EFFF.                         */
#define DPS_BASE      0x0003E400u          /* remembered stove datapoint set (<=3 rows) */
#define OTAPW_BASE    0x0003E800u          /* firmware upload password (own row) */
#define APPIN_BASE    0x0003E900u          /* fixed Wi-Fi access point (own row) */
#define LEDCFG_BASE 0x0003EC00u     /* LED brightness (own row: never touches the Wi-Fi config) */

#endif
