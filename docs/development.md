# Development notes

[Wiki home](README.md)

## Source layout

```
app/      application (setup portal, web OTA, ESPHome API, stove serial link, flash/NVM, WINC bring-up)
app/www/  the web pages; tools/mkpages.py gzips them into app/pages.h at build time
boot/     small bootloader: starts BOOT0 or BOOT1, goes back to the previous version
tools/    build helpers (mkpages.py, mkota.py) and SWD flashing helpers (ESP32 + MicroPython)
```

Building: see [Getting started](getting-started.md#1-build). `build.sh` always
writes to `build/`; `build/fw.elf` is what GDB needs, so rebuild the version
that runs on the module before debugging.

`build.sh` compiles the WINC driver, Monocypher and `noise.c` with
link-time optimisation (about 3 KB smaller); the rest keeps its function
names, which the emulator tests call. `EXTRA=-DNO_RESEARCH` leaves out probe
and listen.

## Test build with a simulated board

A test-only build (`EXTRA=-DSTOVE_SIM ./build.sh ...`) replaces the UART with a
simulated board configured via `POST /stove-sim`; never ship it.

## Debugging recipes

Recipes used while debugging the firmware with OpenOCD + GDB, through any SWD
programmer or over Wi-Fi through the ESP32 bridge
([SWD debugging](swd-debugging.md#gdb-through-openocd)). `build/fw.elf` must match the firmware on the module.

- **Debug mailbox** at `0x20007C00` (`app/dbg.h`): magic, state (5 = STA
  with IP, 3 = setup AP, 4 = connecting), loop tick, last log text at
  `+0x34`, link check at `+0x94`. Readable while the firmware runs: in
  OpenOCD `mdb 0x20007C00 0x98`, or through the ESP32 bridge
  `curl -o mb.bin "http://192.168.4.1/read?key=4Heat&addr=0x20007C00&len=0x98"`.
- **Force a Wi-Fi link drop** (tests the reconnect path): stop at a safe
  point outside the Wi-Fi driver, then send the driver's disconnect request.
  `m2m_wifi_disconnect()` itself is removed by the linker, so call `hif_send`
  directly:

  ```sh
  gdb-multiarch -batch build/fw.elf -ex "target extended-remote :3333" \
    -ex "hbreak led_tick" -ex continue -ex delete \
    -ex "print hif_send(1, 43, 0, 0, 0, 0, 0)" -ex detach
  ```

- **Socket tables** (GDB): `gastrSockets[i].bIsUsed` / `.u16SessionID` is the
  Wi-Fi driver's view (7 TCP sockets: 0 = web listener, 1 = API listener when
  started in that order), `'portal.c'::gCli` and `'esphome_api.c'::gCli` are
  the servers' client slots (`used`, `s`, `last`), `'portal.c'::gHttp` and
  `'esphome_api.c'::gApi` the listeners.
- **Stale client slots**: a slot without socket events for 25 s (web) or 90 s
  (API) is freed, and its socket closed only if the driver still holds it with
  the slot's `session` (`app/winc_socket.c`). To test, open an idle connection,
  stop at `led_tick` and set the slot's `last` to `g_ms - 26000` (API:
  `- 91000`). Measured: the web and the API socket were closed on the next
  loop; one whose `session` had been changed was left open.
- **Symbol addresses** for `mww`/`mdw`: always take them from
  `arm-none-eabi-nm build/fw.elf`, never type them by hand.
