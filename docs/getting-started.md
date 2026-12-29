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

Any SWD programmer works. The included `tools/` use an ESP32 running
MicroPython as a bit-banged SWD host (see `tools/samd_flash.py`). Write:

| File | Address |
|------|---------|
| `images/boot.bin` | `0x00000` |
| `build/fw.bin` | `0x02000` |

The SWD pins are on the debug header P2, see [Hardware](hardware.md).

> ⚠️ Flashing replaces whatever is on the module. Make a full backup of the
> module's flash first if you want to be able to go back.

If the module last ran from BOOT1, it keeps doing so: after writing the app
over SWD, also erase `0x3EA00`–`0x3EBFF` (the slot record), then BOOT0 starts.

### Updating from 1.10.4 or older

The two firmware slots need the new bootloader, which can only be written over
SWD. It does not touch the app or the settings.

- With the old bootloader, uploads work as before (staged, then copied), but
  there is no way back to the previous version, and a file over 80896 bytes
  overwrites the stored list of endpoints, which is then discovered again.
- App files from before 1.12.0 can still be uploaded. They only run in BOOT0;
  if that one is running, the bootloader copies them there and no previous
  version is kept.

## 3. Connect it to your Wi-Fi

Without saved Wi-Fi credentials the module opens a setup hotspot with a
captive portal. Pick your network there and enter its password. Details:
[Wi-Fi](wifi.md).

## 4. Set a password

On first start there is no password. Every page leads to a page that asks only
for a new password and its repeat. **Set it right away**: until then, whoever
opens the page first chooses it. See [Login and password](login-and-password.md).

## 5. Add it to Home Assistant

*Settings → Devices → ESPHome*, by the module's IP. See
[Home Assistant](home-assistant.md).
