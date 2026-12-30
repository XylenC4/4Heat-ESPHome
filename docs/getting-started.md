# Getting started

[Wiki home](README.md)

## 1. Build

Requires `arm-none-eabi-gcc` and `python3`.

```sh
tools/fetch_driver.sh          # fetch the ATWINC host driver (Arduino WiFi101) into vendor/
./build_boot.sh                # -> images/boot.bin   (bootloader @ 0x00000)
./build.sh                     # -> build/fw.bin      (application for both slots)
                               #    every page (app/www/*.html) is gzip-compressed into app/pages.h first
```

## 2. Flash over SWD (first time)

The first install needs an SWD programmer; after that, updates go over Wi-Fi
(see [Firmware update](firmware-update.md)).

Any SWD programmer works; the `tools/` in this repo can also use an ESP32 as
the programmer, which is only a convenience. Wiring and commands for both:
[SWD debugging](swd-debugging.md). Write:

| File | Address |
|------|---------|
| `images/boot.bin` | `0x00000` |
| `build/fw.bin` | `0x02000` |

The SWD pins are on the debug header P2, see [Hardware](hardware.md#debug-header-p2).

> ⚠️ Flashing replaces whatever is on the module. Make a full backup of the
> module's flash first if you want to be able to go back.

If the module last ran from BOOT1, it keeps doing so: after writing the app
over SWD, also erase `0x3EA00`–`0x3EBFF` (the slot record), then BOOT0 starts
(see [Common tasks](swd-debugging.md#common-tasks)).

### Updating from 1.10.4 or older

The bootloader of 1.10.4 and older has a single slot and takes at most 95 KB,
so the current firmware cannot be uploaded through it. Write both files above
over SWD. The settings are kept; endpoint names stored by the old version are
not taken over. Updating from 1.12 to 1.17: see
[Firmware update](firmware-update.md#to-the-116-kb-slots-118).

## 3. Connect it to your Wi-Fi

Without saved Wi-Fi credentials the module opens a setup hotspot with a
captive portal. Pick your network there and enter its password. Details:
[Wi-Fi](wifi.md).

## 4. Set a password

On first start there is no password. Every page leads to a page that asks only
for a new password and its repeat. **Set it right away**: until then, whoever
opens the page first chooses it. See [Login and password](login-and-password.md).

## 5. Add it to Home Assistant

*Settings → Devices → ESPHome*, by the module's IP. Turn on the
[encryption](home-assistant.md#encryption) first (*Firmware update → Home
Assistant encryption*): it is off until then, and the status page warns about
it. See [Home Assistant](home-assistant.md).
