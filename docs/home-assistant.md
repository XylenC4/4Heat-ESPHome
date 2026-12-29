# Home Assistant

[Wiki home](README.md)

The module speaks the **ESPHome native API** (TCP 6053, with optional encryption): no cloud, no
MQTT broker, no custom Home Assistant plugin.

## Adding it

*Settings → Devices → ESPHome*, by the module's IP. The device shows up as
**4Heat-ESPHome**; its device page shows the firmware version.

- Connections are accepted only once the stove's datapoints are known (a set
  remembered from an earlier discovery counts), so Home Assistant never adds a
  half-discovered device.
- During a rediscovery a connected Home Assistant stays connected; new
  connections wait until it has finished.
- When the set of datapoints changes (another board, your own selection, names,
  units or limits), Home Assistant is disconnected briefly so it reads the new
  entity list.

## Encryption

Like ESPHome's `api: encryption: key:` (Noise_NNpsk0_25519_ChaChaPoly_SHA256,
`app/noise.c` with [Monocypher](https://monocypher.org) for X25519 and
ChaCha20-Poly1305). Off by default; *Firmware update → Home Assistant
encryption* (`/encryption`, behind the login) makes a new key, shows it, or
turns encryption off. The status page shows whether it is on, with a warning
box while it is off. The key is kept in flash (`0x3EF00`).

- With a key, a plaintext client is told that the device needs encryption, so
  Home Assistant asks for the key; a wrong key is refused.
- Each connection starts with a key exchange of two X25519 operations, about
  1.9 s each at the module's 8 MHz: about 4 s in which the module does nothing
  else. Home Assistant waits up to 60 s.
- Flash: the encryption takes about 11 KB. Next to the research tools it
  needs the 103 KB slots of 1.16 or the 116 KB slots of 1.18;
  `EXTRA=-DNO_RESEARCH ./build.sh` leaves the [research tools](research-tools.md) out.
- Tested on a PC with Home Assistant's client library (aioesphomeapi): right
  key, no key, wrong key, encryption off, and a simulated 4 s key exchange. On
  the module Home Assistant has been connected with a key since 1.17.0.

## Web interface switch

The switch **Web interface** (Configuration section, on by default) turns the
module's web server off: port 80 is closed, open web connections end, and
nothing answers there (status, lists, settings, password, firmware upload).
The ESPHome API stays, so Home Assistant keeps working, and the switch opens
port 80 again. The setting is kept in flash.

The web server runs anyway:

- until Home Assistant has connected once (*paired*, kept in flash);
- for 5 minutes after each start or reset of the module (one press of the
  reset button is enough). The status page then says the pages are off in
  Home Assistant and has a *Keep them on* button, which turns the switch on
  again (also when Home Assistant is gone);
- in setup mode (access point).

Turn [encryption](#encryption) on first: without it, anyone in the network can
use the switch too.

## Connection handling

- A Home Assistant that disappears (restart, Wi-Fi loss) is cleaned up without
  disturbing other connections.
- Clients silent for 60 s are pinged, and closed if they do not answer within
  another 60 s.
- When both connection slots are taken, the oldest one makes room.

## Entities

Up to 128 endpoints become entities: known IDs first, then unknown read-only
ones, then unknown settings. Which ones can be changed on `/datapoints`, see
[Datapoints](datapoints.md#your-own-selection-names-units-and-limits).

Known IDs (`app/dpinfo.c`) get a name, unit and type, and only take effect if the
stove actually answers them:

| Type | Examples |
|------|----------|
| sensors with units | exhaust / room / boiler water / boiler (tank) temperature (°C), water pressure, fan speeds, hours until service, active setpoint, … |
| text sensors | **State** (Off, Ignition, Running, Modulation, Standby, …), **Error** ("No error", "Ignition failed", "Door open", …), **Combustion phase** (Off, Ignition, Power 1–5, Modulation, …), water pump on/off; a code without text shows as e.g. "Code 35" |
| selects | **Power level** (P1–P6, Auto), **Room fan level** and **Ducted fan level** (1–6, Auto) |
| numbers | **Room temperature setpoint** (5–35 °C), **Boiler target temperature** (30–90 °C) |
| disabled by default (reported on single board models only) | return and outside temperature, oxygen, hot water temperature and target, buffer target, fuel mode (pellet / wood / combi), boiler range limits |

Most boards use 7 = Auto; a stove with 5 power levels may use 6 = Auto and then
shows Auto as "P6".

- **Unknown IDs** keep their raw name (e.g. `J30015`, raw value) and are
  **disabled by default**; enable the ones you want.
- **Unknown settings** (`B…`) also get a raw number control ("B20801 set",
  0–999999), disabled by default, in the Configuration section.
- `B20182` (the controller's service password, on boards that report it) is
  published as "Service password", disabled by default.
- **LED brightness** slider, see [Status page and LEDs](status-and-leds.md#leds).
- **Web interface** switch, see [above](#web-interface-switch).

The meanings come from documentation of other boards and are not yet confirmed on
every stove. The [Clima600](clima600.md) has a table of its own and is only read.

## Stove controls

- a **Stove** thermostat (when the stove reports state + setpoint): Off/Heat turns
  the stove off/on, the target temperature writes the room setpoint, the current
  temperature is the room sensor, and the action shows heating, idle, or fans
  running while extinguishing;
- buttons **Power on**, **Power off** and **Unblock** (commands `J30253`,
  `J30254`, `J30255` with value 1);
- the selects and numbers above.

Writes go out between polls (immediately, even during a discovery), are retried 3
times, and the board's echo updates the value. Only `B` parameters of the set
(within the control's range, or your own [limits](datapoints.md#your-own-selection-names-units-and-limits))
and those three commands are accepted; anything else
is refused and the control snaps back.

Not yet verified on a real stove: how each board confirms writes, and whether
older boards use the same on/off/unblock commands.

## Example dashboard

An example dashboard for a Clima600 (diagram, output states, chart) is in
[`examples/home-assistant`](../examples/home-assistant/README.md).
