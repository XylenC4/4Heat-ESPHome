# Hardware

[Wiki home](README.md)

The **4Heat** Wi-Fi module is a Microchip **SAMW25**: a SAMD21G18A (Cortex-M0+)
plus an ATWINC1500 Wi-Fi chip.

![4Heat Wi-Fi module board (0CST3FR000010_R3) with the SAMW25 module](board.webp)

The connection to the controller is described in
[Datapoints](datapoints.md#serial-link).

## Debug header P2

P2 is a 2×5, 1.27 mm header with SWD on it. Its pinout is **not** the standard
ARM Cortex 10-pin layout, so a stock Cortex debug cable does not fit as is.

The board has no pin numbers printed; the numbers below are the ones used in the
photo, with the board oriented as shown (pin 1 = bottom of the right-hand
column). The ESP32 column gives the GPIO numbers that `tools/` use.

![P2 debug header pinout](debug-header.webp)

| Left column (top → bottom) | ESP32 GPIO | Right column (top → bottom) | ESP32 GPIO |
|----------------------------|------------|-----------------------------|------------|
| 10 · 3V3                   | 15         | 9 · SWDIO                   | 8          |
| 8 · GND                    | 7          | 7 · SWCLK                   | 9          |
| 6 · GND                    | 6          | 5 · NC                      | 11         |
| 4 · NC                     | 5          | 3 · NC                      | 12         |
| 2 · GND                    | 4          | 1 · nRESET                  | 13         |

SWDIO and SWCLK were confirmed by having the firmware toggle them (see
`PIN_BLINK` in `app/main.c`), 3V3 and nRESET with a meter, and GND and NC by
reading the pins from the ESP32. Only SWDIO, SWCLK, nRESET and GND are needed to
flash.

## Wiring an ESP32

`tools/dumplib.py` picks the SWD pins by board, so the same scripts run on either
ESP32:

| P2 pin     | ESP32-S3 | ESP32-C6 SuperMini |
|------------|----------|--------------------|
| 9 · SWDIO  | GPIO8    | GPIO18             |
| 7 · SWCLK  | GPIO9    | GPIO19             |
| 1 · nRESET | GPIO13   | GPIO3              |
| 10 · 3V3   | 3V3      | 3V3                |
| 2 · GND    | GND      | GND                |

> ⚠️ 3V3 joins the two boards' supplies: either the ESP32 powers the module (on
> the bench, from USB) or the module powers the ESP32 (built into the case).
> Never have both powered from separate sources with 3V3 connected; when in
> doubt, connect GND only.

An ESP32-C6 left inside the case gives SWD over Wi-Fi: see
[ESP32 SWD bridge](esp32-swd-bridge.md).

## Flash map

| Address   | Size   | Region |
|-----------|--------|--------|
| `0x00000` | 8 KB   | bootloader |
| `0x02000` | 116 KB | BOOT0: firmware |
| `0x1F000` | 116 KB | BOOT1: firmware |
| `0x3C000` | 8 KB   | your names, units and limits of ESPHome datapoints |
| `0x3E000` | 8 KB   | settings, row by row below, and the EEPROM area |

| Address   | Settings row |
|-----------|--------|
| `0x3E000` | config (Wi-Fi credentials) |
| `0x3E400` | remembered stove datapoints |
| `0x3E800` | web password (salted SHA-256) |
| `0x3E900` | fixed Wi-Fi access point |
| `0x3EA00` | slot record: which one starts (two rows) |
| `0x3EC00` | LED brightness |
| `0x3ED00` | text answers of the last discovery (two rows) |
| `0x3EF00` | ESPHome API encryption key, web interface switch, paired with Home Assistant |
| `0x3F000` | reserved (EEPROM emulation area set in the NVM user row; not erasable by the app) |

Earlier layouts, told apart by the bootloader's mark (`flash_map.h`):

| Versions | BOOT0 | BOOT1 | Names | Discovery list |
|----------|-------|-------|-------|----------------|
| up to 1.15 | 95 KB | `0x1BC00`, 95 KB | `0x19C00` | 42 KB at `0x33800` |
| 1.16, 1.17 | 103 KB | `0x1BC00`, 103 KB | `0x35800` | 26 KB at `0x37800` (1.17: in the browser) |
| 1.18 | 116 KB | `0x1F000`, 116 KB | `0x3C000` | in the browser |

The firmware takes the slots from the bootloader there, so it runs and updates
under each of them; see [Firmware update](firmware-update.md#to-the-116-kb-slots-118).
