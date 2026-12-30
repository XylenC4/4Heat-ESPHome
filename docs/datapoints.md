# Datapoints

[Wiki home](README.md)

## Serial link

`app/stove_link.c` uses the same port as the original module: SERCOM4 USART,
PB10 = TX, PB11 = RX, 9600 8N1, half duplex.

Every frame is 20 bytes:

| Byte | Content |
|------|---------|
| 0 | `0x08` |
| 1 | letter |
| 2–6 | 5-digit ID |
| 7–18 | 12-character value |
| 19 | `0x0D` |

On its own the link only sends **read** queries: `A` (read/write datapoint), `I`
(read-only datapoint), `C` (board identity). `B` and `J` frames write to the
stove and are sent only on an explicit command (Home Assistant or `/datapoints`).

## IDs and number formats

The first digit of an ID is the format of the value, the other four are the
endpoint:

| First digit | Format |
|-------------|--------|
| `2` | unsigned |
| `3` | signed |
| `4` | binary digits |
| `5` | signed, with two decimals |

So `J20017`, `J30017` and `J50017` are one reading. Settings (`B2xxxx`) from
32768 to 65535 are shown as negative numbers (65531 = −5).

## Discovery

Like the original module, nothing about the stove is hardcoded.

1. The board is identified first.
2. On a board seen for the first time, the IDs of the list for that board are
   queried once. The lists use the letters of the answers, as the page shows
   them (`B` is asked as `A`, `J` as `I`, `D`/`F`/`H`/`S`/`U` as
   `C`/`E`/`G`/`R`/`T`):

   | List | IDs | Count | Used |
   |------|-----|-------|------|
   | Clima600 | `B20000-20197 J30000-30255 D10000 F10000 H10102` | 457, about 30 s | on a Clima600 |
   | 4Heat stoves | the 45 IDs named in the stove table (with a few neighbours), `B` and `J` below 30000, and `D`/`F`/`H`/`S`/`U` `10000` | 81 | chosen on the page |
   | Everything | `B20000-21999`, `J20000-21999`, `J30000-30999`, `J40000-40999`, `J50000-50999`, `D`/`F`/`H`/`S`/`U` `10000-10999` | 12000, about 19 minutes | on any other board |

   On a Clima600 every other `J` ID repeats one of `J30000`–`J30255`, and `B`
   answers only in `B20001`–`B20197`. It answers every `G` ID with `H10102`;
   the module keeps only answers to the ID it asked, so the list asks `G10102`.
3. Every ID that answers goes to the `/datapoints` page, which keeps the list
   in the browser (localStorage). The module keeps no list of its own: it only
   needs one for the first setup, and the chosen set is all it stores.

- The module holds about 340 answers in RAM (a 3 KB buffer, shared with the
  [research tools](research-tools.md)) until the page has taken them. While that
  buffer is full the discovery waits; without the page for 2 minutes it pauses
  (Home Assistant values are read meanwhile) and goes on when the page is open
  again. The status page then says it is waiting for the browser. **Keep the
  page open until the discovery is complete.**
- Answers that one browser has taken are not sent to another. With several
  browsers open, start the discovery again for a complete list in one of them.
- When the discovery is complete and you have not chosen yourself, the page
  makes the automatic choice: known IDs first, then unknown read-only values,
  then unknown settings, up to 128; IDs that only repeat another one are left
  out. On a board that is only read ([Clima600](clima600.md)) unknown settings
  and unknown values that are 0 are left out too.
- Answers to the identity letters (`D`/`F`/`H`/`S`/`U`) are text, kept in their
  own list (up to 31; a text repeated by the same letter only once) and never
  offered to Home Assistant.
- The set is remembered in flash with the board identity (also over a firmware
  upload), so after a power cycle it is polled straight away (values unknown
  until the stove answers).
- A different board (new identity, or most stored IDs no longer answering) is
  rediscovered; the page then chooses again.
- A silent stove only marks the values unknown.
- *Rediscover stove datapoints* on the status page starts a new discovery with
  the list of the connected board.
- Another list, or your own: [Start a discovery](#start-a-discovery) on the
  `/datapoints` page.

> Seen on a Clima600 with *Everything*: it answers 5197 of the 7000 `B` and `J`
> IDs. Its settings are B20001–B20197; the read-only IDs are only 256 values,
> repeated every 256 IDs (J4xxxx and J5xxxx in other formats). The names of
> the stove table do not fit it; it has a [table of its own](clima600.md). This
> is why its list asks only 457 IDs.

## The `/datapoints` page

### Start a discovery

The row under the save buttons chooses what a discovery asks:

- the list: *Clima600*, *4Heat stoves* or *Everything* (see
  [Discovery](#discovery)); the connected board's list is marked
  "(connected)" and chosen when you open the page;
- or your own IDs in the text field, in the letters the page shows, e.g.
  `B20000-20197 J30000-30255 D10000`: ranges with `-`, separated by spaces or
  commas, at most 48 ranges, all within *Everything*; overlapping ranges are
  joined. Changing the text makes it *Own list*.

*Start discovery* asks after a confirm, because the new discovery replaces the
one kept in the browser. A running discovery starts again with the new list.
The list you started last is kept in the browser for next time. Anything
outside *Everything*, or text the module cannot read, is refused with a
message. A discovery only reads; nothing is written to the controller.

### Filters

Every column has a filter (▾ in its heading): text it contains, and the values to
show. The ID column also filters by type: parameters, sensors, outputs, unknown
values and repeats. The page shows the list kept in this browser, with the live
values of the ESPHome set over it.

### Your own selection, names, units and limits

- Choose which endpoints are offered to ESPHome (1 to 128). The box beside *ESPHome*
  selects all rows of the current view, as many as ESPHome can take (the page
  says if some were left out), or deselects everything.
- Ticks and configuration are only changes on the page until you press **Save
  ESPHome configuration**; the button counts them ("2 not saved"). They are kept
  in this browser when you leave the page, and the page says so when you come
  back. *Restore ESPHome selection* drops them: the page shows what the module
  has again, and nothing is sent to the module or the controller.
- For every ticked endpoint (also one just ticked), the gear icon in the
  *Access* column (in front of *read now* and *write*), or a click on the name,
  opens the configuration. **Apply** keeps it on the page (the row says "not
  saved"); *Save ESPHome configuration* stores the ticks first, then the
  configuration. In it: your own **name** (32 bytes), **unit** (10 bytes) and, for
  values that can be written (`B`), **limits** (lowest and highest raw value,
  both or none). Empty fields keep what the table has. The unit is free text:
  with your own unit Home Assistant gets no device class (temperature,
  pressure) to check it against. Home Assistant shows them, and its controls
  and the pencil icon accept only values within your limits. 128 entries; when
  they are all used, those of endpoints no longer in the set are reused.
- Chosen or named endpoints are enabled in Home Assistant by default.
- In the same dialog, an **update interval** (0–65535 s) says how often the
  controller is asked for this value; see [Polling](#polling). The name column
  shows it ("every 60 s").
- **Bitwise** makes the value 8 on/off values as well: bits 0–7 get their own
  rows below it (`J30070.0`–`J30070.7`) with their own tick for ESPHome, and are
  on/off sensors in Home Assistant ("T2 buffer bottom bit 3", or with your
  name). The byte itself keeps its tick. `J30016` (relay outputs of the
  Clima600) is bitwise by default and its bits have names; untick *Bitwise* to
  turn that off. At most 16 bitwise endpoints can have some of their bits left
  out.
- Each ticked bit has its own gear icon: its dialog has only a **name** (unit,
  limits, interval and bitwise belong to the byte). Empty: the name the table or
  the byte gives it. Turning *Bitwise* off removes the names of its bits.

All of this is kept in flash (`POST /dp-select`, `POST /dp-meta`). A new
selection, name, unit, limits or bitwise disconnect Home Assistant briefly so
it reads the new list; a new interval does not.

### Polling

The ESPHome set is asked for in rounds, with 2 s between them. Without an
update interval a datapoint is asked in every round: about
every 2–3 s with a handful of datapoints. With one, it is asked only when that
many seconds have passed since its last answer, and Home Assistant keeps the
last value meanwhile. A round in which nothing is due sends nothing.

- A datapoint without a value yet (after a start, or after the controller was
  gone) is asked in every round until it answers.
- The controller counts as gone when none of the datapoints asked in a round
  answers. With only one or two asked, it is asked again in the next round
  first, so a single missed answer changes nothing.
- So with long intervals for every datapoint, a controller that is switched
  off is noticed only when the next one is due.

A write, the arrow icon and the identity check every 10 minutes ask the
controller regardless of the intervals.

### Read and write single values

- The **arrow** icon asks the controller for the value now.
- The **pencil** icon (settings `B…` only) shows the allowed range, asks for
  confirmation, and reads the value back.

The module refuses values outside a known range (your own limits first); for
the Clima600 that is the stricter one of its display and its manual. Settings
without a known range can be written too, after a warning. A setting that is not
in the ESPHome set is read first and written only if the controller answers.

Tested on a Clima600 with positive values, which read back as written. Negative
values, and whether a written value survives a power cut, are not tested yet.

### Save and restore all settings

- **Save** writes a CSV file (comma-separated, UTF-8). The first row names the
  columns, then there is one row per datapoint, also the read-only ones and the
  single bits. With a complete discovery in this browser the file holds every
  datapoint of it. Without one, the settings come from the
  [ID list](#discovery) of the connected device (those that answer), and the
  ESPHome configuration only from the rows the page has (your selection):

  | Column | Content |
  |--------|---------|
  | `ID`, `Name` | the datapoint and its name |
  | `Value (raw)`, `Value` | only for settings (`B…`): the value, read fresh from the controller |
  | `ESPHome` | `1` = offered to Home Assistant, `0` = not |
  | `Own name`, `Unit`, `Lowest (raw)`, `Highest (raw)`, `Update interval (s)`, `Bitwise` | the ESPHome configuration as the module has it; empty = what the table has |
  | `Controller` | the controller's product code |

- **Restore** accepts only a file from a controller with the same product code;
  the columns are found by their names, separated by commas or semicolons (as a
  spreadsheet saves it). It puts the ESPHome configuration of the file on the
  page as unsaved changes, so *Save ESPHome configuration* stores it and
  *Restore ESPHome selection* drops it; datapoints of the file that are not on
  the page are counted (start a discovery to restore them too). Then it reads
  every setting of the file from the controller, lists those that differ, and
  writes the ticked ones one by one, each read back. Values outside a known
  range are left out. No discovery is needed.

Tested on the module: saving the CSV. Tested with the earlier text file:
restoring a file without differences, and one with an ESPHome change (shown as
not saved, then dropped). Writing settings back has only been tested in
simulation so far.
