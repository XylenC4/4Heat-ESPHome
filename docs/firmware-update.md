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

Updating from 1.10.4 or older needs the new bootloader first, see
[Getting started](getting-started.md#updating-from-1104-or-older).
