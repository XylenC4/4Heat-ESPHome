# Wi-Fi

[Wiki home](README.md)

## Setup portal

- Open hotspot with a captive portal, a **live network scan** (name and signal
  strength), manual network name entry and a **rescan** button.
- The credentials are kept in flash; the module reconnects by itself.
- **Double-press reset** brings the setup portal back.
- The module's network name (DHCP hostname) is `4Heat-ESPHome`, not the chip's
  `WINC-xx-yy`.

## Access point selection

For networks with several access points of the same name (`app/wifi_join.c`):

1. Three scans are merged.
2. The access points are tried from strongest to weakest.
3. The first where the DNS server answers is used, or the strongest that gave an
   IP if DNS answers nowhere.

A **fixed access point** (MAC address) can be picked on `/wifi` or in the setup
portal. Both list each network once as *Automatic* (all its access points) and
the single access points below. If the fixed one can't be joined in 3 rounds,
all are tried again. This is not guaranteed, see [Known issues](known-issues.md).

`/wifi` also shows every other network found before the last connect (2.4 GHz only).

## Wi-Fi finder

Finds a good place for the module (or for the access point or a repeater).
*Start Wi-Fi finder* on `/wifi` turns it on for 5 min; *Stop Wi-Fi finder*
ends it sooner. While it runs, the LEDs show the signal of the connected access
point instead of their [usual meaning](status-and-leds.md#leds):

| LED   | Meaning |
|-------|---------|
| blue  | the signal compared with the best one since the start: full = as good as the best, dimmer = worse, dark = 15 dB or more below it; fast blink = no signal yet (not connected) |
| green | the signal is getting better |
| red   | the signal is getting worse |

The signal is read twice a second and smoothed; *better* or *worse* means at
least 1 dB against the value 2 s before, so move slowly and wait 2–3 s at each
place. The LEDs use their full brightness, whatever the *LED brightness* setting.
The page shows the signal, the best signal and the time left.

`POST /wifi-find?1` starts it, `POST /wifi-find?0` stops it; both and
`GET /wifi-find.txt` answer `seconds left;signal;best;trend` (dBm, smoothed;
trend `1` better, `-1` worse, `0` steady; signal `0` = none yet).

## Wi-Fi log

On `/wifi`, and as text on `GET /wifilog.txt` (`app/wifilog.c`):

- drops, failed joins, lost router pings, and restarts with their reason (such as
  `Restarting: firmware update to BOOT1`; each start also says which slot runs);
- for the last 6 h, every 2 min: the signal, router pings, and web requests
  received and answered.

Kept in RAM: it survives restarts, not a power cut.

## Keeping the connection alive

| Check | What it does |
|-------|--------------|
| **No connection** | no connection within 5 min: reboot, which also resets the Wi-Fi chip |
| **Watchdog** (~8 s) | the module resets and recovers by itself if it hangs |
| **Link check** | pings the gateway every 30 s; reboots (~5 s offline) after 3 missed replies, or after 5 min without an IP once the link had worked |
| **Wi-Fi chip check** | reboots when the Wi-Fi chip refuses 5 commands in a row (~10 s) |
| **Server check** | see below |

The link check only arms after the first answered ping, so a router that
ignores pings never causes reboots. Its reboots are counted in the debug
mailbox (`0x20007C94`: reboots << 16 | armed << 15 | misses).

### Server check

A server could stay dead for hours while the router still answered pings. So:

- After the Wi-Fi comes back, the web server and the Home Assistant API are
  opened again. If one of them is refused (2 s) or not listening (10 s), both are
  opened again, 3 times, then the module restarts.
- When Home Assistant was connected since power-up but nothing came from it for
  5 min while the module was connected, the module restarts. If Home Assistant
  still stays away, the next restart waits 10, 20, 40, then 80 min.

Tested against a simulated Wi-Fi chip; runs on the module, not yet seen there in
a real dropout.
