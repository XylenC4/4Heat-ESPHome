# 4Heat-ESPHome wiki

Everything about the firmware, one topic per page. New here? Start with
**[Getting started](getting-started.md)**.

## Using the module

| Page | What it covers |
|------|----------------|
| [Getting started](getting-started.md) | build, first flash, Wi-Fi setup, first password |
| [Login and password](login-and-password.md) | login, lockout after wrong passwords, forgotten password |
| [Wi-Fi](wifi.md) | setup portal, access point selection, Wi-Fi finder, Wi-Fi log, link and server check |
| [Firmware update](firmware-update.md) | uploads, the two slots, going back to the previous version |
| [Status page and LEDs](status-and-leds.md) | status page, text lists, what the LEDs mean |
| [Home Assistant](home-assistant.md) | ESPHome API, encryption, web interface switch, entities, stove controls |

## The controller

| Page | What it covers |
|------|----------------|
| [Datapoints](datapoints.md) | serial protocol, discovery and its ID lists per device, IDs and formats, `/datapoints`, reading and writing, backup and restore |
| [Clima600](clima600.md) | the Tiemme Clima600 heating controller |
| [Research tools](research-tools.md) | probe scan and listen mode |

## Hardware and development

| Page | What it covers |
|------|----------------|
| [Hardware](hardware.md) | board, debug header P2, flash map |
| [SWD debugging](swd-debugging.md) | flashing and debugging with any SWD programmer or an ESP32; SWD over Wi-Fi with an ESP32 inside the case, HTTP API, GDB |
| [Development notes](development.md) | source layout, test build, debugging recipes |
| [Known issues](known-issues.md) | what is known not to work, or not tested yet |
