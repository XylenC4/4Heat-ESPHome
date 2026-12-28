# 4Heat SAMW25 custom firmware

Open-source replacement firmware for the **4Heat** Wi-Fi module — a Microchip
**SAMW25** (SAMD21G18A Cortex-M0+ + ATWINC1500 Wi-Fi). It gives the module a
local, cloud-free setup experience, over-the-air updates, and a native
**Home Assistant** interface. Bare-metal C, no RTOS.

![4Heat Wi-Fi module board (0CST3FR000010_R3) with the SAMW25 module](docs/board.webp)

## Features

- **Wi-Fi setup portal** — open SoftAP + captive portal with a **live network
  scan** (SSID + signal strength), manual SSID entry, and a **rescan** button.
- **Persistent credentials** in flash, with automatic station reconnect.
- **Network name** `4Heat-ESPHome` (DHCP hostname) instead of the chip's `WINC-xx-yy`.
- **Access point selection** (`app/wifi_join.c`) for networks with several
  access points of the same name. Three scans are merged, then the access
  points are tried from strongest to weakest; the first where the DNS server
  answers is used, or the strongest that gave an IP if DNS answers nowhere.
  - A fixed access point (MAC address) can be picked on `/wifi` or in the setup portal. Both list each network once as
    *Automatic* (all its access points) and the single access points below. If it can't be joined in 3
    rounds, all are tried again.
  - `/wifi` also shows every other network found before the last connect (2.4 GHz only).
  - No connection within 5 min: reboot, which also resets the Wi-Fi chip.
- **Wi-Fi log** (`app/wifilog.c`) on `/wifi`, as text on `GET /wifilog.txt`:
  drops, failed joins, lost router pings and restarts with their reason (such as
  `Restarting: firmware update to BOOT1`; each start also says which slot runs), and
  for the last 6 h, every 2 min, the signal, router pings, and web requests
  received and answered. Kept in RAM: it survives restarts, not a power cut.
- **Web firmware update** (`/update`) — two firmware slots, BOOT0 and BOOT1: an upload is written to
  the one that is not running, checked there against the SHA-256 in the file, and
  started. The running firmware is not touched until then, so an interrupted, damaged
  or wrong file changes nothing.
  - The previous version is kept. **Press reset 5 times**, each within 10 s of the last,
    to go back to it (and again to return). A new version that hangs 3 times before it
    has run for a minute is replaced by the previous one by itself and not started again.
    Whenever the other slot starts, also after an upload, **all three LEDs blink fast
    for 10 s**, then the firmware starts. (Going back with the button and after hangs
    was tested on the module; that a hung version is not started again only in an emulator.)
  - `GET /stove.txt` shows which one runs (`boot=0` or `boot=1`), whether there is a version to go back to,
    and `trial=1` during the first minute of a new one.
  - **Every page needs a login** (`/login`, a session cookie, `HttpOnly`,
    `SameSite=Strict`, ends after 12 h unused or with *Log out*); scripts can send
    the password as the `X-OTA-Password` header instead. **First start**: there is
    no password yet, every page leads to one that asks only for a new password
    and its repeat (8-32 characters, no spaces); nothing else works until it is
    set, and that browser is then logged in. Set it right after installing: until
    then, whoever opens the page first sets it. The old default `4Heat` is not
    accepted. Changing the password needs the current one and ends every other session.
  - **Wrong passwords**: from one address the first 5 are free, then it waits
    30 s, doubled with each further mistake (at most 1 h); more than 30 wrong ones
    in 10 min from anywhere stop all password checks for 10 min (logged-in
    browsers keep working). The password is kept in flash as a salted SHA-256.
  - Forgot it? Double-press reset and set a new one on the setup hotspot's
    *Firmware update* page (linked from its login page): no old password needed there.
    Over SWD, erasing the row `0x3E800`-`0x3E8FF` clears the password, and the
    module starts with the first-start page again (with the ESP32 bridge:
    `POST /flash?addr=0x3E800` with 256 bytes of `0xFF`). Tested on the module.
  - One upload at a time; a second one gets HTTP 409. An upload that goes
    silent is dropped after 20 s.
  - From a shell: `curl -m 40 -H 'X-OTA-Password: ...' --data-binary @build/fw.bin http://<ip>/ota`
- **Double-press reset** to force the setup portal back up.
- **Watchdog** (~8 s) — the module resets and recovers by itself if it ever hangs.
- **Link check** — the module pings its gateway every 30 s and reboots itself
  (~5 s offline) after 3 missed replies, or after 5 min without an IP once
  the link had worked. It only arms after the first answered ping, so a
  router that ignores pings never causes reboots. It also reboots when the
  Wi-Fi chip refuses 5 commands in a row (~10 s). Reboots by the check are
  counted in the debug mailbox (`0x20007C94`: reboots << 16 | armed << 15 |
  misses).
- **Server check** — after the Wi-Fi comes back, the web server and the Home
  Assistant API are opened again; if one of them is refused (2 s) or not
  listening (10 s), both are opened again, 3 times, then the module restarts.
  And when Home Assistant was connected since power-up but nothing came from it
  for 5 min while the module was connected, the module restarts; if Home
  Assistant still stays away, the next restart waits 10, 20, 40, then 80 min.
  (A server could stay dead for hours while the router still answered pings.
  Tested against a simulated Wi-Fi chip; runs on the module, not yet seen there
  in a real dropout.)
- **Home Assistant via the ESPHome native API** (TCP 6053, plaintext) — no
  cloud, no MQTT broker, no custom HA plugin. Add it in HA under
  *Settings → Devices → ESPHome* by the module's IP. The device shows up as
  **4Heat-ESPHome**; its device page shows the firmware version.
  - Connections are accepted only once the stove's datapoints are known (a set
    remembered from an earlier discovery counts), so Home Assistant never adds
    a half-discovered device. During a rediscovery a connected Home Assistant
    stays connected; new connections wait until it has finished.
  - Robust against dropped connections: a Home Assistant that disappears
    (restart, Wi-Fi loss) is cleaned up without disturbing other connections,
    clients silent for 60 s are pinged and closed if
    they do not answer within another 60 s, and when both connection slots are
    taken the oldest one makes room.
- **Stove serial link** (`app/stove_link.c`) — same port as the original
  module: SERCOM4 USART, PB10 = TX, PB11 = RX, 9600 8N1, half duplex. Every
  frame is 20 bytes: `0x08`, letter, 5-digit ID, 12-char value, `0x0D`.
  On its own the link only sends **read** queries (`A` read/write datapoint,
  `I` read-only datapoint, `C` board identity); `B`/`J` frames write to the
  stove and are sent only on an explicit command from Home Assistant.
- **Probe scan** (`/probe`, for research) — asks the chosen letters (never `B`
  or `J`: those write) with the IDs `PP000`–`PP009` (PP = 00–99) or with every
  ID of a range, and keeps every frame that comes back in the other firmware
  slot (marked invalid first; the next upload overwrites it). The same answer for
  the following IDs is one row with first and last ID and a count; the page shows
  each frame as text and hex, updates while the probe runs and has the column
  filters of `/datapoints`; `/probe.txt` as text.
  **Only the default letters `ACEGIRT` are known to just read.** Other letters
  can change settings: a probe with all letters once set 15 settings of a
  Clima600 to −256 (most likely letter `N`, not reproducible on purpose). The
  page asks before it sends other letters; save all settings on `/datapoints`
  first and compare them afterwards with *Restore settings from a file*.
- **Listen mode** (`/sniff`, for research) — the module sends nothing and records
  every byte the controller sends (with time and UART errors) at a chosen baud
  rate, for example while the controller is switched off and on. Kept in the
  other firmware slot as well; `/sniff.txt` as text. A Clima600 sends only ten
  0.5 ms pulses when it starts, no data.
- **Runtime datapoint discovery** — like the original module, nothing about the
  stove is hardcoded. The board is identified first; on a board seen for the
  first time every ID in A20000–21999 and I20000–21999 / 30000–30999 /
  40000–40999 / 50000–50999, and in 10000–10999 with each identity letter
  `C`/`E`/`G`/`R`/`T`, is queried once (about 19 minutes) and every ID that answers
  is listed on `/datapoints` with its name (if known) and value. Answers to the
  identity letters (`D`/`F`/`H`/`S`/`U`) are text, kept in their own list at the
  end and never offered to Home Assistant. Up to 128 of
  them become Home Assistant entities: known IDs first, then unknown read-only
  ones, then unknown settings (see *Known datapoints* below). IDs that only
  repeat another one are left out. On a board that is only read (Clima600),
  so are unnamed settings and unnamed values that are 0 and never changed. The set
  is remembered in flash with the board identity, so after a power cycle it is
  polled straight away (values unknown until the stove answers). A different
  board (new identity, or most stored IDs no longer answering) is rediscovered
  and replaces the set; Home Assistant is disconnected so it re-reads the
  entity list. A silent stove only marks the values unknown.
- **Watching all endpoints** (`app/endpoints.c`) — after each round of Home
  Assistant values the module reads the next 64 of the other endpoints. For
  each endpoint that changed it keeps the last 5 different values, how often
  each was seen and since when, and the number of changes. Kept in RAM: it
  survives restarts and uploads, not a power cut (218 values in total).
  Boards that repeat their read-only values under several IDs are recognised;
  only the first of the repeats is read.
- **Your own names and selection** on `/datapoints`: name an endpoint (128 names,
  32 bytes each), and choose which ones are offered to ESPHome (1 to 128).
  Every column has a filter (▾ in its heading): text it contains, and the
  values to show. The box beside *ESP* selects all rows of the current view, as many
  as ESPHome can take (the page says if some were left out), or deselects everything.
  Chosen or named endpoints are enabled in Home Assistant by default. Both
  are kept in flash. Home Assistant is disconnected briefly to read the new
  list. *Automatic selection* goes back to the default choice.
- **IDs and number formats** — the first digit of an ID is the format of the
  value, the other four are the endpoint: `2` unsigned, `3` signed, `4` binary
  digits, `5` signed with two decimals. `J20017`, `J30017` and `J50017` are one
  reading. Settings (`B2xxxx`) from 32768 to 65535 are shown as negative numbers
  (65531 = −5).
- **Known datapoints** (`app/dpinfo.c`) — IDs the table knows get a name,
  unit and type, and only take effect if the stove actually answers them:
  - sensors with units: exhaust / room / boiler water / boiler (tank) temperature (°C),
    water pressure, fan speeds, hours until service, active setpoint, …
  - text sensors: **State** (Off, Ignition, Running, Modulation, Standby, …),
    **Error** ("No error", "Ignition failed", "Door open", …), **Combustion
    phase** (Off, Ignition, Power 1–5, Modulation, …), water pump on/off;
    a code without text shows as e.g. "Code 35";
  - selects: **Power level** (P1–P6, Auto), **Room fan level** and **Ducted
    fan level** (1–6, Auto). Most boards use 7 = Auto; a stove with 5 power
    levels may use 6 = Auto and then shows Auto as "P6";
  - numbers: **Room temperature setpoint** (5–35 °C), **Boiler target
    temperature** (30–90 °C);
  - reported on single board models only, so disabled by default: return and
    outside temperature, oxygen, hot water temperature and target, buffer target, fuel mode (pellet / wood / combi),
    boiler range limits.

  Unknown IDs keep their raw name (e.g. `J30015`, raw value) and are
  **disabled by default**; enable the ones you want in Home Assistant. Unknown
  read/write parameters (`B…`) also get a raw number control ("B20801 set",
  0–999999), disabled by default and in the Configuration section.
  `B20182` (the controller's service password, on boards that report it) is
  published as "Service password", disabled by default. The meanings come from
  documentation of other boards and are not yet confirmed on every stove.
- **Read and write single values** on `/datapoints`: the arrow icon asks the controller
  for the value now. The pencil icon (settings `B…` only) shows the
  allowed range, asks for confirmation, and reads the value back. The module itself
  refuses values outside a known range; for the Clima600 that is the stricter one of
  its display and its manual. Settings without a known range can be written too,
  after a warning. Tested on a Clima600
  with positive values, which read back as written; negative values, and whether a
  written value survives a power cut, are not tested yet.
- **Save and restore all settings** on `/datapoints`: *Save* reads every setting (`B…`)
  fresh from the controller into a text file. *Restore* accepts only a complete file from
  a controller with the same product code, lists the settings that differ, and writes
  the ticked ones one by one, each read back. Values outside a known range are left
  out. Restoring has only been tested in simulation so far.
- **Filter by type** in the ID column of `/datapoints`: parameters, sensors, outputs,
  unknown values and repeats.
- **Clima600 heating controller** (Tiemme, product code `SYEVO0000552`) — not a
  stove, so it has a table of its own and is **only read** by Home Assistant: no buttons,
  thermostat or number controls in Home Assistant, and the module refuses every
  write from there. Named are T1–T5 (`J30069`–`J30073`, with the meaning they have in system
  6), THS300, THS403, THS404, THS408, COU001, TIM000–TIM006, TIM008, TIM009,
  TIM011 and TIM012, and THS201, THS301, THS405, THS407 and the
  hystereses. Names marked "(unconfirmed)" fit the controller's display, but not
  only at this place. All other endpoints keep their raw names.
  `J30016` holds the relay outputs as bits. They are listed as `J30016.0`–
  `J30016.7` and are on/off sensors in Home Assistant: P1–P6 = bits 0–5 (P3 opens
  and P4 closes the mixer, P6 is the heating pump; P5, burner request, is
  unconfirmed). The mixer steps last only seconds, so some are missed. The byte (a
  number) and each bit can be chosen separately; together they count as one endpoint.
- **Stove controls** in Home Assistant:
  - a **Stove** thermostat (when the stove reports state + setpoint): Off/Heat
    turns the stove off/on, the target temperature writes the room setpoint,
    the current temperature is the room sensor, and the action shows heating,
    idle, or fans running while extinguishing;
  - buttons **Power on**, **Power off** and **Unblock** (commands `J30253`,
    `J30254`, `J30255` with value 1);
  - the selects and numbers above.

  Writes go out between polls (immediately, even during a discovery), are
  retried 3 times, and the board's echo updates the value. Only discovered `B`
  parameters (within the control's range) and those three commands are
  accepted; anything else is refused and the control snaps back.
- **Status page** shows the link state, the controller's product code, version,
  revision, firmware code and date (`?` = not answered), whether Home Assistant is connected, and
  has a *Rediscover stove datapoints* button; `/datapoints` lists all endpoints and fills its table as the data arrive, also while a discovery is running (kept in flash, also over a firmware upload), `GET /datapoints.txt` and `GET /changes.txt` the same as text (the page itself loads `/datapoints.txt?short`, where ranges like `*J30256-30999` stand for IDs that only repeat others); `GET /stove.txt` lists the link state
  (incl. confirmed/failed writes and `ha=` connected API clients) and every raw value.
- **Status LEDs** (all three on the module):

  | LED   | Meaning |
  |-------|---------|
  | blue  | on = connected to Wi-Fi, fast blink = connecting, slow blink = setup hotspot |
  | green | on = Home Assistant connected |
  | red   | on = stove not answering (also before the first discovery), blink = stove reports an error, safety stop or block |

  Brightness is set with the **LED brightness** slider in Home Assistant
  (Configuration section, 0–100 %, 0 = all off). It is hardware PWM, so there is no
  flicker, and the value is kept across power cycles (saved 10 s after the last change).

> Seen on one real stove board: it answers 5197 of the 7000 IDs. Its settings
> are B20001–B20197; the read-only IDs are only 256 values, repeated every 256
> IDs, with I4xxxx showing them in binary and I5xxxx times 100. The names in
> the table below do not all fit it: temperatures that change while it heats
> are at J30070–J30073, while J30005, J30006 and J30017 stay 0.
>
> Not yet verified on a real stove: how each board confirms writes,
> and whether older boards use the same on/off/unblock commands. A test-only build
> (`EXTRA=-DSTOVE_SIM ./build.sh ...`) replaces the UART with a simulated board
> configured via `POST /stove-sim`; never ship it.

An example dashboard for a Clima600 (diagram, output states, chart) is in
[`examples/home-assistant`](examples/home-assistant/README.md).

## Layout

```
app/    application (setup portal, web OTA, ESPHome API, stove serial link, flash/NVM, WINC bring-up)
boot/   small bootloader: starts BOOT0 or BOOT1, goes back to the previous version
tools/  SWD flashing helpers (ESP32 + MicroPython as a bit-banged SWD programmer)
```

## Build

Requires `arm-none-eabi-gcc`.

```sh
tools/fetch_driver.sh          # fetch the ATWINC host driver (Arduino WiFi101) into vendor/
./build_boot.sh                # -> images/boot.bin   (bootloader @ 0x00000)
./build.sh                     # -> build/fw.bin      (application for both slots, needs python3)
                               #    app/www/*.html are gzip-compressed into app/pages.h first
```

## Flash (SWD)

Any SWD programmer works. The included `tools/` use an ESP32 running MicroPython
as a bit-banged SWD host (see `tools/samd_flash.py`): write `boot.bin` at
`0x00000` and the app at `0x02000`.

If the module last ran from BOOT1, it keeps doing so: after writing the app over SWD
also erase `0x3EA00`-`0x3EBFF` (the slot record), then BOOT0 starts.

**Updating from 1.10.4 or older:** the two slots need the new bootloader, which can only
be written over SWD. It does not touch the app or the settings.
- With the old bootloader, uploads work as before (staged, then copied), but there is no
  way back to the previous version, and a file over 80896 bytes overwrites the stored
  list of endpoints, which is then discovered again.
- App files from before 1.12.0 can still be uploaded. They only run in BOOT0; if that
  one is running, the bootloader copies them there and no previous version is kept.

### Debug header (P2)

P2 is a 2×5, 1.27 mm header with SWD on it. Its pinout is **not** the standard
ARM Cortex 10-pin layout, so a stock Cortex debug cable does not fit as is.
The board has no pin numbers printed; the numbers below are the ones used in
the photo, with the board oriented as shown (pin 1 = bottom of the right-hand
column). The ESP32 column gives the GPIO numbers that `tools/` use.

![P2 debug header pinout](docs/debug-header.webp)

| Left column (top → bottom) | ESP32 GPIO | Right column (top → bottom) | ESP32 GPIO |
|----------------------------|------------|-----------------------------|------------|
| 10 · 3V3                   | 15         | 9 · SWDIO                   | 8          |
| 8 · GND                    | 7          | 7 · SWCLK                   | 9          |
| 6 · GND                    | 6          | 5 · NC                      | 11         |
| 4 · NC                     | 5          | 3 · NC                      | 12         |
| 2 · GND                    | 4          | 1 · nRESET                  | 13         |

SWDIO and SWCLK were confirmed by having the firmware toggle them (see
`PIN_BLINK` in `app/main.c`), 3V3 and nRESET with a meter, and GND and NC by
reading the pins from the ESP32. Only SWDIO, SWCLK, nRESET and GND are needed
to flash.

`tools/dumplib.py` picks the SWD pins by board, so the same scripts run on
either ESP32:

| P2 pin     | ESP32-S3 | ESP32-C6 SuperMini |
|------------|----------|--------------------|
| 9 · SWDIO  | GPIO8    | GPIO18             |
| 7 · SWCLK  | GPIO9    | GPIO19             |
| 1 · nRESET | GPIO13   | GPIO3              |
| 10 · 3V3   | 3V3      | 3V3                |
| 2 · GND    | GND      | GND                |

3V3 joins the two boards' supplies: either the ESP32 powers the module (on the
bench, from USB) or the module powers the ESP32 (built into the case). Never
have both powered from separate sources with 3V3 connected; when in doubt,
connect GND only.

### SWD over Wi-Fi (ESP32 inside the case)

With an ESP32-C6 wired to P2 and left inside the case, `tools/swd_wifi.py`
gives SWD access over Wi-Fi, so the module can be debugged or recovered
without opening it. The module's firmware does not know about it and runs
the same with or without the ESP32.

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

**Connection log.** Every 10 s, also while it sleeps, the ESP32 reads over SWD
whether the firmware runs, its Wi-Fi state and IP, the link check, the reset
cause, the reason the firmware gave for its last restart and the slot it runs
in (firmware 1.12.2 and later), and the green and red LEDs (green = Home
Assistant connected, red = no answer from the controller), without stopping the module. A line goes to its
own flash when something changed, else every 10 min (`tools/connlog.py`, about
5 nights). `http://192.168.4.1/` shows it as a table with a summary; times
come from the browser's clock and are known back to the ESP32's last power-up.

Every request needs the password as `?key=`, by default `4Heat`. Change it at
the bottom of `http://192.168.4.1/` (8 to 32 letters, digits or symbols, no
spaces; the current one is needed). Until then the page shows a warning: with
the default password, anyone in radio range of the open access point gets full
control of the module, including reading its Wi-Fi password. The password is
kept in the ESP32's flash (`key.cfg`); deleting that file brings back `4Heat`.
Only the log (`/`, `/log.txt`) needs no password; everything else does,
also the logging switch.

| Request                                   | Does                                              |
|-------------------------------------------|---------------------------------------------------|
| `GET /`, `GET /log.txt` (no key)          | connection log of the module, see below |
| `POST /password`, body `old=…&new=…`      | change the password |
| `POST /logging?on=1` or `on=0`            | logging on (stays awake, everything on) or off (5-min window, then sleep) |
| `GET /status`                             | target IDs, firmware state, IP, last log, time left |
| `GET /read?addr=0&len=0x40000`            | raw read (default: the whole 256 KiB flash, ~85 s) |
| `POST /flash?addr=0x2000` + image as body | write, verify, reset (36 KiB app: ~40 s)          |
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

**Updating the ESP32 over Wi-Fi.** Files sent with `/put` are syntax-checked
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

**GDB through OpenOCD.** During the window the ESP32 also serves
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

Flash through OpenOCD (the same image `/flash` takes; ~28 s with verify):

```sh
$OO/bin/openocd -s $OO/share/openocd/scripts -f tools/openocd-4heat-dap.cfg \
  -c "init; reset halt; program build/fw.bin 0x2000 verify; reset run; shutdown"
```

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
> link check (see the feature list) only catches it once the Wi-Fi chip has
> dropped off completely. `POST /reset` is quicker.

First install on the ESP32 (MicroPython 1.29 or later) over USB:

```sh
mpremote cp tools/dumplib.py tools/samd_flash.py tools/cmsis_dap.py tools/swd_sleep.py tools/swd_wifi.py : \
  + cp tools/swd_main.py :main.py + reset
```

For maintenance over USB later, press Ctrl-C in the REPL while a window is
open.

> ⚠️ Flashing replaces whatever is currently on the module. Make a full backup
> of the module's flash first if you want to be able to revert.

## Development notes

Recipes used while debugging the firmware over Wi-Fi (OpenOCD + GDB through
the ESP32, see above). `build/fw.elf` must match the firmware on the module.

- **Debug mailbox** at `0x20007C00` (`app/dbg.h`): magic, state (5 = STA
  with IP, 3 = setup AP, 4 = connecting), loop tick, last log text at
  `+0x34`, link check at `+0x94`. Readable while the firmware runs:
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

### Known issues

- **The password is only as private as the network.** The pages are plain HTTP,
  so the password and the session cookie travel unencrypted. SWD access
  (including the ESP32 bridge) bypasses it. The Home Assistant API (port 6053)
  has no password: whoever reaches it sees the selected values and can write the
  settings Home Assistant may write.
- A lockout is per address and for all addresses together: someone on the
  network who keeps guessing can keep the login closed for others for up to 10
  min at a time (logged-in browsers keep working).
- Not tested on the module: setting a new password in setup mode without the old one, and
  `POST /save` (Wi-Fi settings) being ignored outside setup mode.
- **Wi-Fi chip degrades after a connection flood while the core is
  stopped** (see the halt table above; measured with a test build that stalls
  the main loop). Two forms:
  - 45 s with new connections every 2 s: the chip refuses every command. The
    link check notices and the module was back ~25 s after the stall (~2 min
    before this check).
  - 2 min with new connections every 10 s: every second page load fails, all
    of them after ~3.5 min. The link check did **not** notice this within the
    4.5 min observed. Cause unknown.
- Names and the selection of endpoints were tested on the module with a
  minimal ESPHome client, not yet with Home Assistant itself. After renaming,
  Home Assistant may keep the old entity ID.
- **A fixed access point is not guaranteed.** The Wi-Fi chip's driver can only
  be told a channel. If several access points of the network share one, the
  chip chooses; the module checks the MAC address and tries again.
- Access point selection was tested on hardware in automatic mode with two
  access points on one channel at about -90 dBm (once it needed about 1:45 min
  to connect); the reboot after 5 min without a connection has worked there
  too. A fixed MAC and switching between access points were only tested in a
  simulation.
- **Aborted downloads:** when a client drops a page while it is being sent, the
  Wi-Fi chip gives the socket to the next connection. If that one comes within
  about 15 ms, the chip puts the unsent piece of the old page before the
  reply. Later connections are fine (measured from 20 ms on). The firmware
  cannot prevent this; loading the page again helps.
- The link check's "no IP for 5 min" reboot path has not been tested.

## Flash map

| Address   | Region                      |
|-----------|-----------------------------|
| `0x00000` | bootloader (8 KB)           |
| `0x02000` | BOOT0: firmware (95 KB)     |
| `0x19C00` | names given to endpoints (8 KB) |
| `0x1BC00` | BOOT1: firmware (95 KB)     |
| `0x33800` | list of the last discovery (42 KB) |
| `0x3E000` | config (Wi-Fi credentials)  |
| `0x3E400` | remembered stove datapoints |
| `0x3E800` | web password (salted SHA-256) |
| `0x3E900` | fixed Wi-Fi access point    |
| `0x3EA00` | slot record: which one starts (two rows) |
| `0x3EC00` | LED brightness              |
| `0x3ED00` | text answers of the last discovery (two rows) |
| `0x3F000` | reserved (EEPROM emulation area set in the NVM user row; not erasable by the app) |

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
