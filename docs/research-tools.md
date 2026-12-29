# Research tools

[Wiki home](README.md)

Two tools for finding out more about a controller. Like the discovery, both
send what they find to their page, which keeps it in the browser
(localStorage). The module only holds what the page has not taken yet, in the
same 3 KB buffer in RAM that the discovery uses, so only one of the three can
run at a time. Nothing goes to flash; the previous firmware stays available.

- **Keep the page open while it runs.** Starting again on the page replaces
  what this browser keeps. Rows that one browser has taken are not sent to
  another.
- A discovery waiting for the *Datapoints* page blocks both: open that page
  until the discovery is complete first. *Rediscover stove datapoints* stops a
  running probe or listen run.

## Probe scan (`/probe`)

Asks the chosen letters with either:

- the IDs `PP000`–`PP009` (PP = 00–99), or
- every ID of a range.

`B` and `J` are never sent (they write). Every frame that comes back goes to
the page. The same answer for the following IDs is one row with first and last
ID and a count. When the buffer is full the probe waits for the page (Home
Assistant values are still read); without the page for 2 minutes it stops.

The page shows each frame as text and hex, updates while the probe runs, and has
the column filters of `/datapoints`. `/probe.txt` shows as text what the module
still holds.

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
switched off and on. One row per burst (a new one after a gap of more than 3
byte times, after 32 bytes or at an error). The controller does not wait: the
page asks every half second, and what does not fit in the buffer (about 2.5 s
at 9600 baud without a pause) is lost. The page counts lost bytes, and the
next row says *lost before*. `/sniff.txt` shows as text what the module still
holds.

A Clima600 sends only ten 0.5 ms pulses when it starts, no data.
