/* Shared flash layout for the SAMW25 custom firmware (SAMD21, 256 KiB). */
#ifndef FLASH_MAP_H
#define FLASH_MAP_H

#define BOOT_BASE     0x00000000u
#define BOOT_SIZE     0x00002000u          /* 8 KiB  */
#define APP_BASE      0x00002000u
/* Bootloader | BOOT0 | BOOT1 | data (names, discovery list, settings).
   Up to 1.15 the slots had 95 KiB, with the names between them and a 42 KiB
   list. A bootloader with BOOT_MARK3 knows the 103 KiB slots; with an older
   one the app keeps to APP_MAX_OLD (ota.c), so every mix still updates.     */
#define APP_MAX       0x00019C00u          /* 103 KiB, also LENGTH in flash.ld.in */
#define APP_MAX_OLD   0x00017C00u          /* 95 KiB: slots of a bootloader without BOOT_MARK3 */
#define STAGE_BASE    0x0001BC00u          /* second firmware slot, as big as the first at APP_BASE */
#define DPNAME_BASE   0x00035800u          /* 8 KiB: names given to endpoints */
#define DPNAME_PREV   0x00019C00u          /* their place up to 1.15 (now in BOOT0): moved at the start */
#define SCAN_BASE     0x00037800u          /* 26 KiB: list of the last discovery */
#define SCAN_END      0x0003E000u

/* Up to 1.10.4 the staging area began at 0x20000 and held the list too. The
   bootloader looks in both places. The app uploads to the old place unless the
   bootloader has this mark at 0x1C (a reserved vector, 0 before): so every mix of old
   and new can still be updated over Wi-Fi.                                   */
#define STAGE_OLD     0x00020000u
#define DPNAME_OLD    0x0001E000u
#define BOOT_MARK     0x3250414Du          /* two slots of 95 KiB */
#define BOOT_MARK3    0x3350414Du          /* two slots of 103 KiB */

/* An upload goes to the slot that is not running and is started from there. The
   firmware is linked for BOOT0; the file brings a list of the addresses to
   change for BOOT1 and a SHA-256 (tools/mkota.py). A file without them (up to
   1.11.0) runs in BOOT0 only: the bootloader copies it there if necessary.  */
#define FILE_MARK     0x31424146u          /* vector 7 of an app whose file has that footer */
#define FOOT_MAGIC    0x42414834u          /* "4HAB" */
#define FOOT_LEN      48u                  /* magic, image length, table length, 0, SHA-256 */
#define CONFIG_BASE   0x0003E000u          /* 8 KiB config */
#define CONFIG_SIZE   0x00002000u
/* NOTE: this module's NVM user row sets EEPROM=2, which reserves the LAST 4 KiB
   (0x3F000-0x3FFFF) for EEPROM emulation: row erase from the app does not work
   there. Keep all our flash data in 0x3E000-0x3EFFF.                         */
#define DPS_BASE      0x0003E400u          /* remembered stove datapoint set (<=3 rows) */
#define OTAPW_BASE    0x0003E800u          /* firmware upload password (own row) */
#define APPIN_BASE    0x0003E900u          /* fixed Wi-Fi access point (own row) */
#define SLOTREC_BASE  0x0003EA00u          /* which slot starts (slot.h), two rows */
#define LEDCFG_BASE 0x0003EC00u     /* LED brightness (own row: never touches the Wi-Fi config) */
#define TEXTLOG_BASE  0x0003ED00u          /* text answers of the last discovery (textlog.h), two rows */
#define APIKEY_BASE   0x0003EF00u          /* ESPHome API encryption key (apikey.h), own row */

#endif
