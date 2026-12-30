# SWD debugging

[Wiki home](README.md)

The module's SAMD21 is programmed and debugged over SWD on the debug header
P2 (pinout: [Hardware](hardware.md#debug-header-p2)). SWD is needed for the
first install, for writing a new bootloader, and to recover a module that no
longer answers over Wi-Fi; after the first install, firmware updates normally
go over Wi-Fi ([Firmware update](firmware-update.md)).

> **The ESP32 is only for easy access.** The `tools/` in this repo turn a
> cheap ESP32 into an SWD host, and an ESP32-C6 left inside the case gives SWD
> over Wi-Fi, so the module can be flashed and debugged without opening it.
> It is not required: **any generic SWD programmer** (a CMSIS-DAP probe, a
> J-Link, a Raspberry Pi Debug Probe, …) with OpenOCD can be used instead. The
> module's firmware does not know about the ESP32 and runs the same with or
> without it.

## With any SWD programmer

Connect these P2 pins to the programmer:

| P2 pin     | Programmer |
|------------|------------|
| 9 · SWDIO  | SWDIO |
| 7 · SWCLK  | SWCLK |
| 1 · nRESET | nRESET (optional, for `reset halt`) |
| 2 · GND    | GND |
| 10 · 3V3   | target voltage sense (VTref), if the programmer has one |

> ⚠️ Pin 10 is the module's own 3V3. Do not power the module from the
> programmer while it is also powered by the controller.

The SAMD21 is a standard OpenOCD target (`target/microchip/samdxx.cfg`,
chip `samd21g18a`). Example with a CMSIS-DAP probe (for a J-Link use
`interface/jlink.cfg`):

```sh
# full backup of the 256 KiB flash
openocd -f interface/cmsis-dap.cfg -c "transport select swd" \
  -c "set CHIPNAME samd21g18a" -f target/microchip/samdxx.cfg \
  -c "init; reset halt; dump_image backup.bin 0x0 0x40000; reset run; shutdown"

# bootloader and firmware
openocd -f interface/cmsis-dap.cfg -c "transport select swd" \
  -c "set CHIPNAME samd21g18a" -f target/microchip/samdxx.cfg \
  -c "init; reset halt; program images/boot.bin 0x0 verify" \
  -c "program build/fw.bin 0x2000 verify; reset run; shutdown"
```

Without `-c shutdown` OpenOCD stays connected, and
`gdb-multiarch build/fw.elf -ex "target extended-remote :3333"` debugs the
module as described in [GDB through OpenOCD](#gdb-through-openocd). This
project's own testing was done through the ESP32; a commercial probe has not
been tried on this module yet.

## Common tasks

| Task | Address | ESP32 bridge (HTTP API below) | OpenOCD command |
|------|---------|-------------------------------|-----------------|
| Full flash backup | `0x0`, 256 KiB | `GET /read` | `dump_image backup.bin 0x0 0x40000` |
| Write the bootloader | `0x00000` | `POST /flash?addr=0x0` + `images/boot.bin` | `program images/boot.bin 0x0 verify` |
| Write the firmware | `0x02000` | `POST /flash?addr=0x2000` + `build/fw.bin` | `program build/fw.bin 0x2000 verify` |
| Start BOOT0 again after writing the app | erase `0x3EA00`–`0x3EBFF` (slot record) | `POST /flash?addr=0x3EA00` + 512 bytes `0xFF` | `flash erase_address 0x3EA00 0x200` |
| Clear the web password | erase `0x3E800`–`0x3E8FF` | `POST /flash?addr=0x3E800` + 256 bytes `0xFF` (tested) | `flash erase_address 0x3E800 0x100` |

> ⚠️ Flashing replaces whatever is currently on the module. Make a full backup
> of the module's flash first if you want to be able to revert.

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

The pins were identified with an ESP32-S3 wired to all ten pins of P2:

| Left column (top → bottom) | ESP32-S3 GPIO | Right column (top → bottom) | ESP32-S3 GPIO |
|----------------------------|---------------|-----------------------------|---------------|
| 10 · 3V3                   | 15            | 9 · SWDIO                   | 8             |
| 8 · GND                    | 7             | 7 · SWCLK                   | 9             |
| 6 · GND                    | 6             | 5 · NC                      | 11            |
| 4 · NC                     | 5             | 3 · NC                      | 12            |
| 2 · GND                    | 4             | 1 · nRESET                  | 13            |

On the bench the ESP32 runs MicroPython as a bit-banged SWD host
(`tools/samd_flash.py`, see [First install](#first-install) below).

## ESP32 SWD bridge (SWD over Wi-Fi)

With an ESP32-C6 wired to P2 and left inside the case, `tools/swd_wifi.py`
gives SWD access over Wi-Fi, so the module can be debugged or recovered
without opening it.

### When it is awake

After the ESP32 powers up, or the module is reset by its button or power, it:

1. opens its own access point **`4Heat-swd`** (no password, the ESP32 is at
   `192.168.4.1`); it never joins another network;
2. serves the HTTP API below for at least 5 minutes, and as long as a device
   is connected to `4Heat-swd` (until 30 s after it left), the API is being
   used (each request keeps it open for at least 2 more minutes) or debugging
   is going on: during a CMSIS-DAP session, and while the module's core is
   stopped. A core that stays stopped with nobody on `4Heat-swd` for 10 min is
   resumed, so the module is never left stopped;
3. while the connection log is on (the default; switched on
   `http://192.168.4.1/`, with the password), stays awake with everything on (log, HTTP API, SWD
   over Wi-Fi) for as long as it has power. Only with logging off does it end
   the window above: it
   turns Wi-Fi off, releases the SWD lines and goes into deep sleep
   (`tools/swd_sleep.py`). A timer wakes it every 10 s to read the firmware's
   loop counter and the reset cause over SWD; if the module was reset by its
   button or power it opens a new window. Reboots by the firmware itself
   (update, link check, watchdog) do not. nRESET is not used as the wake-up
   pin: that drives pulls on it and can keep the module in reset.

If the module's firmware is not running, a press of the reset button is not
noticed; switch the power off and on instead, that always opens a window.

> Measured with a build that still joined the home network: over 45 s of deep
> sleep the module answered 22 of 22 page loads, and a firmware update
> did not open a window. The access point of this version was tested. Not yet
> confirmed on hardware: the wake-up by the reset button.

Whenever the ESP32 is not in the middle of a request, SWDIO, SWCLK and nRESET
are inputs without pulls, the same as nothing being connected.

### Connection log

Every 10 s, also while it sleeps, the ESP32 reads over SWD
whether the firmware runs, its Wi-Fi state and IP, the link check, the reset
cause, the reason the firmware gave for its last restart and the slot it runs
in (firmware 1.12.2 and later), and the green and red LEDs (green = Home
Assistant connected, red = no answer from the controller), without stopping the module. A line goes to its
own flash when something changed, else every 10 min (`tools/connlog.py`, about
5 nights). `http://192.168.4.1/` shows it as a table with a summary; times
come from the browser's clock and are known back to the ESP32's last power-up.

### Password

Every request needs the password as `?key=`, by default `4Heat`. Change it at
the bottom of `http://192.168.4.1/` (8 to 32 letters, digits or symbols, no
spaces; the current one is needed). Until then the page shows a warning: with
the default password, anyone in radio range of the open access point gets full
control of the module, including reading its Wi-Fi password. The password is
kept in the ESP32's flash (`key.cfg`); deleting that file brings back `4Heat`.
Only the log (`/`, `/log.txt`) needs no password; everything else does,
also the logging switch.

### HTTP API

| Request                                   | Does                                              |
|-------------------------------------------|---------------------------------------------------|
| `GET /`, `GET /log.txt` (no key)          | connection log of the module, see above |
| `POST /password`, body `old=…&new=…`      | change the password |
| `POST /logging?on=1` or `on=0`            | logging on (stays awake, everything on) or off (5-min window, then sleep) |
| `GET /status`                             | target IDs, firmware state, IP, last log, time left |
| `GET /read?addr=0&len=0x40000`            | raw read (default: the whole 256 KiB flash, ~85 s) |
| `POST /flash?addr=0x2000` + image as body | write, verify, reset (100 KB firmware: ~2 min)    |
| `GET /regs`                               | core registers; halts for the read, then resumes (stays halted if it was) |
| `POST /halt`                              | stop the core and show its registers              |
| `POST /resume`                            | let the core run again                            |
| `POST /reset`                             | pulse nRESET                                      |
| `POST /off`                               | close the window now                              |
| `POST /put?file=swd_wifi.py` + file as body | replace one of the ESP32's own `.py` files     |
| `POST /restart`                           | restart the ESP32 (loads updated files)           |

```sh
K=4Heat; E=http://192.168.4.1            # connected to 4Heat-swd
curl "$E/status?key=$K"
curl -o backup.bin "$E/read?key=$K"    # full flash backup
curl --data-binary @build/fw.bin "$E/flash?key=$K&addr=0x2000"
curl "$E/regs?key=$K"                  # where is the firmware right now?
```

`/regs` returns r0–r12, sp, lr, pc, xpsr, msp, psp, PRIMASK/CONTROL, the
active exception and why the core halted. Look up an address with
`arm-none-eabi-addr2line -f -e build/fw.elf 0x4658`. A halted module is
offline (Wi-Fi and the stove link stop), but it is not reset: the watchdog
pauses while the core is halted. A `/halt` resumes by itself after 60 s,
at `/off` and when the window closes, so the module is never left stopped.
`/reset` and `/flash` also end a halt.

### Updating the ESP32 over Wi-Fi

Files sent with `/put` are syntax-checked
before they replace anything, and the old version is kept as `*.bak`. If an
updated file still fails to load after `/restart`, `main.py` puts the `.bak`
files back and restarts, so Wi-Fi access survives a bad update:

```sh
for f in dumplib.py samd_flash.py cmsis_dap.py swd_sleep.py swd_wifi.py; do
  curl --data-binary @tools/$f "$E/put?key=$K&file=$f"
done
curl --data-binary @tools/swd_main.py "$E/put?key=$K&file=main.py"
curl -X POST "$E/restart?key=$K"
```

### GDB through OpenOCD

During the window the ESP32 also serves
**CMSIS-DAP over TCP on port 4441** (`tools/cmsis_dap.py`), so the module can
be debugged with GDB: breakpoints, stepping, variables, backtraces against
`build/fw.elf`, and flashing. It needs an OpenOCD newer than 0.12.0 (0.12.0,
what most distributions ship, has no CMSIS-DAP TCP backend). Build it from
source:

```sh
git clone --depth 1 https://github.com/openocd-org/openocd.git && cd openocd
./bootstrap && ./configure --prefix=$HOME/opt/openocd --enable-cmsis-dap-tcp
make -j && make install
```

Then, from the same computer, send the password once: the debugger port takes
a device only for 10 min after it used the right password (a running session
is not cut):

```sh
curl -s "http://192.168.4.1/status?key=4Heat" >/dev/null   # your password
OO=$HOME/opt/openocd
$OO/bin/openocd -s $OO/share/openocd/scripts -f tools/openocd-4heat-dap.cfg
gdb-multiarch build/fw.elf -ex "target extended-remote :3333"
```

#### Flashing through OpenOCD

The same image `/flash` takes; ~28 s with verify for a 36 KiB build:

```sh
$OO/bin/openocd -s $OO/share/openocd/scripts -f tools/openocd-4heat-dap.cfg \
  -c "init; reset halt; program build/fw.bin 0x2000 verify; reset run; shutdown"
```

#### Speed

Measured over Wi-Fi:

| Step                            | time   |
|---------------------------------|-------:|
| OpenOCD start (find the target) | 0.9 s  |
| GDB connect + halt              | 0.4 s  |
| backtrace                       | 0.1 s  |
| breakpoint + continue until hit | 0.4 s  |
| `next` twice                    | 4.4 s  |
| `finish`                        | 0.7 s  |

CMSIS-DAP sends whole lists of SWD transfers in one packet (all core
registers, a block of memory), so most GDB actions cost a few Wi-Fi round
trips. The SWD bits are clocked by MicroPython `viper` code writing the GPIO
registers directly. `next`/`step` are the slowest (GDB steps one instruction
at a time); `until <line>` and `advance <function>` are quicker.

#### While a debugger is connected

While OpenOCD is connected the ESP32 serves only OpenOCD, so the HTTP API
does not answer. When GDB detaches the module runs again (set in the
config), and at the end of the window the ESP32 removes any breakpoints and
watchpoints that are left and lets the core run, so a forgotten debug
session cannot leave the module stopped or crash it later.

> ⚠️ Keep halts short, and keep other clients away from the module while it
> is halted. Measured (the Wi-Fi chip keeps accepting TCP connections on its
> own while the core is halted, but nobody handles them):
>
> | Halt  | Traffic to the module during the halt            | After resuming |
> |-------|--------------------------------------------------|----------------|
> | 20 s  | normal                                           | fine           |
> | 2 min | pings only (plus Home Assistant reconnecting)     | fine, web page back after ~7 s |
> | 2 min | a new TCP connection to ports 80 and 6053 every 10 s | servers dead; Wi-Fi gone ~1.5 min later; link check rebooted it ~3.5 min after resuming |
> | 5 min | the same TCP connections every 10 s              | Wi-Fi gone after ~3 min of the halt; link check rebooted it ~65 s after resuming |
>
> When it does go wrong the firmware still believes it is connected; the
> link check (see [Wi-Fi](wifi.md#keeping-the-connection-alive)) only catches it once the Wi-Fi chip has
> dropped off completely. `POST /reset` is quicker.

### First install

On the ESP32 (MicroPython 1.29 or later), over USB:

```sh
mpremote cp tools/dumplib.py tools/samd_flash.py tools/cmsis_dap.py tools/swd_sleep.py tools/swd_wifi.py : \
  + cp tools/swd_main.py :main.py + reset
```

For maintenance over USB later, press Ctrl-C in the REPL while a window is
open.

> ⚠️ Flashing replaces whatever is currently on the module. Make a full backup
> of the module's flash first if you want to be able to revert.
