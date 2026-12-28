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

## Relay outputs

`J30016` holds the relay outputs as bits. They are listed as `J30016.0`–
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
