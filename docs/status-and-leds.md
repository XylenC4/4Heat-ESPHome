# Status page and LEDs

[Wiki home](README.md)

## Status page (`/`)

The main page. Its links lead to *All datapoints*, *Wi-Fi*, *Encryption* (the
[ESPHome key](home-assistant.md#encryption)), *Password* (the password section
of the Firmware update page, see [Login and password](login-and-password.md)),
*Firmware update* and *Log out*.
It shows:

- link state;
- the controller's product code, version, revision, firmware code and date
  (*not reported* = the controller does not answer it; *unconfirmed* = taken
  from an answer that does not match the question exactly); `/stove.txt` shows
  `?` for those it does not answer;
- whether Home Assistant is connected;
- whether the [ESPHome encryption](home-assistant.md#encryption) is on, with a
  warning box at the top while it is off, and a link to the key page; the
  [Web interface switch](home-assistant.md#web-interface-switch) in Home
  Assistant can turn the web server off (it runs for 5 min after a reset, with
  a *Keep them on* button);
- a *Rediscover stove datapoints* button: a discovery with the
  [ID list](datapoints.md#discovery) of the connected board, then the
  `/datapoints` page (another list: [Start a discovery](datapoints.md#start-a-discovery));
  while a discovery waits for that page (which keeps the list), it says so;
- links to *All datapoints*, *Wi-Fi*, *Firmware update* and *Log out*;
- links to the [research tools](research-tools.md) *Probe scan* and *Listen mode*
  (not in a build with `-DNO_RESEARCH`).

## Text lists

| Request | Content |
|---------|---------|
| `GET /status.txt` | what the status page shows, `key=value` per line |
| `GET /apikey.txt` | the ESPHome encryption key, or `off` |
| `GET /page.txt` | `pw= ap= auth=`: password set, setup mode, logged in (for the login and password pages; needs no login) |
| `GET /dp-ranges.txt` | the ID lists for a discovery: `#n` (the connected board's list), then `name;IDs` per line |
| `GET /home.svg` | the home icon in the page titles (back to the main page): stored once, gzip-compressed, kept by the browser for a day; needs no login |
| `GET /stove.txt` | link state (incl. confirmed/failed writes and `ha=` connected API clients), slots (see [Firmware update](firmware-update.md#which-version-runs)), every raw value |
| `GET /datapoints.txt` | the ESPHome set with live values, then the text answers; first line: discovery state |
| `GET /scan.txt?from=N` | the discovery's answers from number N on; frees those before N (what the `/datapoints` page collects) |
| `GET /wifilog.txt` | the [Wi-Fi log](wifi.md#wi-fi-log) |
| `GET /wifi-find.txt` | the [Wi-Fi finder](wifi.md#wi-fi-finder): seconds left, signal, best signal, trend |
| `GET /probe.txt`, `GET /sniff.txt` | [research tools](research-tools.md) |

A discovery with an own list: `POST /stove-rescan` with the header
`X-Range: B20000-20197 J30000-30255` (answers `Discovery started: N IDs.`, or
400 with the reason); without the header it uses the connected board's list.

All of them except `/page.txt` and `/home.svg` need a [login](login-and-password.md) (or the password header).

Every page is a fixed file in `app/www/`, gzip-compressed into the firmware at
build time (`tools/mkpages.py`) and sent as it is; its script loads the live
values from these lists.

## LEDs

| LED   | Meaning |
|-------|---------|
| blue  | on = connected to Wi-Fi, fast blink = connecting, slow blink = setup hotspot |
| green | on = Home Assistant connected |
| red   | on = stove not answering (also before the first discovery), blink = stove reports an error, safety stop or block |
| all three, fast | for 10 s when the other firmware slot starts |

While the [Wi-Fi finder](wifi.md#wi-fi-finder) runs (up to 5 min), the LEDs
show the Wi-Fi signal instead.

Brightness is set with the **LED brightness** slider in Home Assistant
(Configuration section, 0–100 %, 0 = all off). It is hardware PWM, so there is
no flicker, and the value is kept across power cycles (saved 10 s after the last
change).
