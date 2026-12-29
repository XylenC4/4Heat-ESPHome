# Clima600

[Wiki home](README.md)

The Tiemme **Clima600** (product code `SYEVO0000552`) is a heating controller, not
a stove. It has a table of its own and is **only read** by Home Assistant: no
buttons, thermostat or number controls there, and the module refuses every write
from Home Assistant. Single settings can still be written on
[`/datapoints`](datapoints.md#read-and-write-single-values).

## Named endpoints

| Endpoint | Name |
|----------|------|
| `J30069`–`J30073` | T1–T5, with the meaning they have in system 6 |
| settings | THS300, THS403, THS404, THS408, COU001, TIM000–TIM006, TIM008, TIM009, TIM011, TIM012, THS201, THS301, THS405, THS407 and the hystereses |

Names marked "(unconfirmed)" fit the controller's display, but not only at this
place. All other endpoints keep their raw names.

## Identification

| Field | Shown | Why |
|-------|-------|-----|
| product | `SYEVO0000552` | answer to `C` |
| version | 1 | answer to `E` |
| revision | 0102 (unconfirmed) | it answers every `G` ID with `H10102`: the first digit of the ID, then `0102`, value 0; the meaning of `0102` is not confirmed |
| firmware, date | not reported | it never answers `R` or `T` |

It shows its firmware (e.g. `FTC1009000005.1.6`) only on its own display at
start-up; this code was not found in anything it answered over the serial link.

It answers `C` the same for every ID; the discovery keeps such a repeated text
once, see [Datapoints](datapoints.md#discovery).

## Discovery

A discovery on a Clima600 asks only `B20000-20197 J30000-30255 D10000 F10000
H10102` (457 IDs, about 30 seconds instead of 19 minutes): every other `J` ID repeats one
of `J30000`–`J30255`. See [Datapoints](datapoints.md#discovery).

## Relay outputs

`J30016` holds the relay outputs as bits. It is bitwise by default (see
[Datapoints](datapoints.md#your-own-selection-names-units-and-limits)): the bits are listed as `J30016.0`–
`J30016.7` and are on/off sensors in Home Assistant:

| Bit | Output | Meaning |
|-----|--------|---------|
| 0 | P1 | |
| 1 | P2 | |
| 2 | P3 | opens the mixer |
| 3 | P4 | closes the mixer |
| 4 | P5 | burner request (unconfirmed) |
| 5 | P6 | heating pump |

The mixer steps last only seconds, so some are missed. The byte (a number) and
each bit can be chosen separately; together they count as one endpoint.

## Writing

The module refuses values outside the stricter range of the controller's display
and its manual. See [Datapoints](datapoints.md#read-and-write-single-values).

## Research

What the [probe scan and listen mode](research-tools.md) found on a Clima600:

- A probe with all letters once set 15 settings to −256 (most likely letter `N`,
  not reproducible on purpose). Only `ACEGIRT` are known to just read.
- When it starts, it sends only ten 0.5 ms pulses, no data.

## Example dashboard

[`examples/home-assistant`](../examples/home-assistant/README.md): diagram, output
states, chart.
