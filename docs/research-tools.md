# Research tools

[Wiki home](README.md)

Two tools for finding out more about a controller. Both keep their data in the
other firmware slot: it is marked invalid first, so there is **no version to go
back to** until the next upload, which overwrites the data.

## Probe scan (`/probe`)

Asks the chosen letters with either:

- the IDs `PP000`–`PP009` (PP = 00–99), or
- every ID of a range.

`B` and `J` are never sent (they write). Every frame that comes back is kept.
The same answer for the following IDs is one row with first and last ID and a
count.

The page shows each frame as text and hex, updates while the probe runs, and has
the column filters of `/datapoints`. `/probe.txt` gives the same as text.

> ⚠️ **Only the default letters `ACEGIRT` are known to just read.** Other letters
> can change settings: a probe with all letters once set 15 settings of a
> Clima600 to −256 (most likely letter `N`, not reproducible on purpose).
>
> The page asks before it sends other letters. Save all settings on
> `/datapoints` first, and compare them afterwards with *Restore settings from a
> file* (see [Datapoints](datapoints.md#save-and-restore-all-settings)).

## Listen mode (`/sniff`)

The module sends nothing and records every byte the controller sends, with its
time and UART errors, at a chosen baud rate: for example while the controller is
switched off and on. `/sniff.txt` gives the same as text.

A Clima600 sends only ten 0.5 ms pulses when it starts, no data.
