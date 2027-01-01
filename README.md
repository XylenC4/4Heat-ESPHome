# 4Heat SAMW25 custom firmware

Open-source replacement firmware for the **4Heat** Wi-Fi module, a Microchip
**SAMW25** (SAMD21G18A Cortex-M0+ + ATWINC1500 Wi-Fi). It gives the module a
local, cloud-free setup, over-the-air updates, and a native **Home Assistant**
interface. Bare-metal C, no RTOS.

![4Heat Wi-Fi module board (0CST3FR000010_R3) with the SAMW25 module](docs/board.webp)

## What it does

- **Home Assistant** through the ESPHome native API, with optional encryption:
  no cloud, no MQTT broker, no plugin. → [Home Assistant](docs/home-assistant.md)
- **Finds the controller's datapoints by itself**, asking only the IDs known to
  matter for the connected device (a Clima600 in about 30 seconds), names the
  known ones, and lets you name and choose the rest.
  → [Datapoints](docs/datapoints.md#discovery)
- **Reads and writes settings**, and saves and restores all of them.
  → [Datapoints](docs/datapoints.md#the-datapoints-page)
- **Tiemme Clima600** heating controller support, read-only in Home Assistant.
  → [Clima600](docs/clima600.md)
- **Wi-Fi setup portal**, access point selection, a Wi-Fi finder that shows
  the signal on the LEDs, and self-healing connection checks. → [Wi-Fi](docs/wifi.md)
- **Firmware updates over Wi-Fi** with two slots and a way back to the previous
  version. → [Firmware update](docs/firmware-update.md)
- **Every page behind a login**, with a lockout after wrong passwords.
  → [Login and password](docs/login-and-password.md)
- **Research tools** to probe and listen to the controller.
  → [Research tools](docs/research-tools.md)

## Quick start

```sh
tools/fetch_driver.sh && ./build_boot.sh && ./build.sh
```

1. Flash `images/boot.bin` at `0x00000` and `build/fw.bin` at `0x02000` over SWD.
2. Join the module's setup hotspot and pick your Wi-Fi.
3. Open the module's page and **set a password right away**.
4. In Home Assistant: *Settings → Devices → ESPHome*, the module's IP.

Step by step: **[Getting started](docs/getting-started.md)**.

## Documentation

All topics are in the **[wiki](docs/README.md)**:

| Using the module | The controller | Hardware and development |
|------------------|----------------|--------------------------|
| [Getting started](docs/getting-started.md) | [Datapoints](docs/datapoints.md) | [Hardware](docs/hardware.md) |
| [Login and password](docs/login-and-password.md) | [Clima600](docs/clima600.md) | [SWD debugging](docs/swd-debugging.md) |
| [Wi-Fi](docs/wifi.md) | [Research tools](docs/research-tools.md) | [Development notes](docs/development.md) |
| [Firmware update](docs/firmware-update.md) | | [Known issues](docs/known-issues.md) |
| [Status page and LEDs](docs/status-and-leds.md) | | |
| [Home Assistant](docs/home-assistant.md) | | |

Example dashboards: [`examples/home-assistant`](examples/home-assistant/README.md).

## Sources

The datapoint names, units and state/error texts in `app/dpinfo.c` were compiled
from community reverse engineering; the wording in the table is our own. Thanks to:

- [xcrittpm/ha-redpod-4heat](https://github.com/xcrittpm/ha-redpod-4heat) (MIT) —
  local Home Assistant integration; datapoints confirmed on a real stove
  (hours until service, active setpoint, fan levels, combustion phase, error codes).
- [zaubererty/homeassistant-4heat](https://github.com/zaubererty/homeassistant-4heat) (MIT) —
  Home Assistant integration with the datapoint, state and error catalog.
- [leoshusar/homeassistant-4heat](https://github.com/leoshusar/homeassistant-4heat) —
  fork of the integration above.
- [leoshusar/4heat-esphome](https://github.com/leoshusar/4heat-esphome) (MIT) —
  ESPHome component for the same serial protocol.
- [Home Assistant community forum, thread 374040](https://community.home-assistant.io/t/374040) —
  users' findings per controller board (meanings, scaling, which boards answer which IDs).

## Disclaimer

This is an independent, community project. It is **not affiliated with,
authorized, sponsored, or endorsed by** the maker of the "4Heat" product or any
related company. "4Heat" and any other product or company names are trademarks
of their respective owners and are used here only descriptively, to identify the
hardware this firmware is compatible with. No manufacturer firmware, code, or
other proprietary material is included in this repository.

Use at your own risk. Flashing custom firmware may void warranties and can
render the device inoperable; you are responsible for complying with the laws
and agreements that apply to you.

## License

MIT — see [LICENSE](LICENSE). The ATWINC host driver fetched into `vendor/` is
third-party code under its own license.
