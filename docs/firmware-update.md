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

1.17 needs the 103 KB slots of 1.16. It keeps the chosen set, the names and all
settings, and does not discover again. It no longer keeps the list of the last
discovery in flash: a new discovery hands its answers to the `/datapoints` page,
which keeps them in the browser (see [Datapoints](datapoints.md#discovery)).

## To the 116 KB slots (1.18)

1.18 joins the free space to the slots: 116 KB each, BOOT1 moves to `0x1F000`
and the names to `0x3C000` (see the [flash map](hardware.md#flash-map)). The new
BOOT1 covers the old place of the names, so the order matters:

1. Upload 1.18 over Wi-Fi as usual (under 103 KB). It starts in the other
   slot and moves the names to `0x3C000`.
2. Upload 1.18 once more, so that it runs in **BOOT0**. `/stove.txt` shows
   `boot=0`.
3. Only then write the new bootloader (`images/boot.bin` from
   `./build_boot.sh`) to `0x0` over SWD, e.g. with the
   [ESP32 bridge](esp32-swd-bridge.md): `POST /flash?addr=0x0`. Read it back
   before resetting. It starts 1.18 in BOOT0.
4. From now on uploads may be up to 116 KB. The first one goes to the new
   BOOT1; until then 5 presses of the reset button do not go back (the old
   BOOT1 is no longer where the bootloader looks).

Under the 1.16 bootloader 1.18 accepts only files up to 103 KB, and `mkota.py`
says when a build is bigger. From 1.12–1.15 (95 KB slots) do steps 1 and 2
with `EXTRA=-DNO_RESEARCH ./build.sh` (about 92 KB), and upload the full build
after step 3; this way is not tested yet. With the ESP32 bridge, steps 1 and 2 can also be
one write of `build/fw_a.bin` to `0x2000`.

Updating from 1.10.4 or older needs both files written over SWD, see
[Getting started](getting-started.md#updating-from-1104-or-older).
