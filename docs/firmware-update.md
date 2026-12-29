# Firmware update

[Wiki home](README.md)

Upload a new `build/fw.bin` on `/update` (after [logging in](login-and-password.md)),
or from a shell:

```sh
curl -m 40 -H 'X-OTA-Password: ...' --data-binary @build/fw.bin http://<ip>/ota
```

## Two slots

The module has two firmware slots, BOOT0 and BOOT1. An upload is:

1. written to the slot that is not running,
2. checked there against the SHA-256 in the file,
3. started.

The running firmware is not touched until then, so an interrupted, damaged or
wrong file changes nothing.

- One upload at a time; a second one gets HTTP 409.
- An upload that goes silent is dropped after 20 s.

## Going back to the previous version

The previous version is kept.

- **Press reset 5 times**, each within 10 s of the last, to go back to it (and
  again to return).
- A new version that hangs 3 times before it has run for a minute is replaced by
  the previous one by itself, and not started again.
- Whenever the other slot starts, also after an upload, **all three LEDs blink
  fast for 10 s**, then the firmware starts.

Going back with the button and after hangs was tested on the module; that a hung
version is not started again only in an emulator.

## Which version runs?

`GET /stove.txt` shows:

| Field | Meaning |
|-------|---------|
| `boot=0` / `boot=1` | the slot that runs |
| `other=1` | there is a version to go back to |
| `trial=1` | the first minute of a new version |

The version number itself is on the device page in Home Assistant.

## To the 103 KB slots (1.16)

1.16 gives each slot 103 KB instead of 95 KB (see the
[flash map](hardware.md#flash-map)). The bootloader checks the slot size, so
the bigger slots need its new version, written over SWD. In this order:

1. Upload the build without probe and listen (`EXTRA=-DNO_RESEARCH
   ./build.sh`, under 95 KB) over Wi-Fi as usual. It starts in the other
   slot, moves the endpoint names and discovers the datapoints again (the list
   has a new format; Home Assistant keeps its entities).
2. Write the new bootloader (`images/boot.bin` from `./build_boot.sh`) to
   `0x0` over SWD, e.g. with the [ESP32 bridge](esp32-swd-bridge.md):
   `POST /flash?addr=0x0`. Read it back before resetting.
3. Upload the full build (`./build.sh`, with probe and listen) over Wi-Fi.

In any mix the update keeps working: with the old bootloader 1.16 accepts
only files up to 95 KB, and the old bootloader starts 1.16. Do not go back
to 1.15 or older after step 1: a discovery there writes its list over the
new names and the end of BOOT1.

## 1.17: the datapoint list moves to the browser

1.17 needs the 103 KB slots (1.16). It keeps the chosen set, the names and all
settings, and does not discover again. It no longer keeps the list of the last
discovery in flash: a new discovery hands its answers to the `/datapoints` page,
which keeps them in the browser (see [Datapoints](datapoints.md#discovery)).

Updating from 1.10.4 or older needs the new bootloader first, see
[Getting started](getting-started.md#updating-from-1104-or-older).
