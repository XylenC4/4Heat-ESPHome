# Status page and LEDs

[Wiki home](README.md)

## Status page (`/`)

- link state;
- the controller's product code, version, revision, firmware code and date
  (*not reported* = the controller does not answer it; *unconfirmed* = taken
  from an answer that does not match the question exactly); `/stove.txt` shows
  `?` for those it does not answer;
- whether Home Assistant is connected;
- a *Rediscover stove datapoints* button;
- links to *All datapoints*, *Wi-Fi*, *Firmware update* and *Log out*;
- links to the [research tools](research-tools.md) *Probe scan* and *Listen mode*.

## Text lists

| Request | Content |
|---------|---------|
| `GET /stove.txt` | link state (incl. confirmed/failed writes and `ha=` connected API clients), slots (see [Firmware update](firmware-update.md#which-version-runs)), every raw value |
| `GET /datapoints.txt` | all endpoints, as on `/datapoints` |
| `GET /datapoints.txt?short` | the same, with ranges like `*J30256-30999` for IDs that only repeat others (what the page loads) |
| `GET /changes.txt` | the endpoints that changed, see [Datapoints](datapoints.md#watching-all-endpoints) |
| `GET /wifilog.txt` | the [Wi-Fi log](wifi.md#wi-fi-log) |
| `GET /probe.txt`, `GET /sniff.txt` | [research tools](research-tools.md) |

All of them need a [login](login-and-password.md) (or the password header).

## LEDs

| LED   | Meaning |
|-------|---------|
| blue  | on = connected to Wi-Fi, fast blink = connecting, slow blink = setup hotspot |
| green | on = Home Assistant connected |
| red   | on = stove not answering (also before the first discovery), blink = stove reports an error, safety stop or block |
| all three, fast | for 10 s when the other firmware slot starts |

Brightness is set with the **LED brightness** slider in Home Assistant
(Configuration section, 0–100 %, 0 = all off). It is hardware PWM, so there is
no flicker, and the value is kept across power cycles (saved 10 s after the last
change).
