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
2. On a board seen for the first time, every ID in these ranges is queried once
   (about 19 minutes):
   - `A20000`–`21999`
   - `I20000`–`21999`, `30000`–`30999`, `40000`–`40999`, `50000`–`50999`
   - `10000`–`10999` with each identity letter `C`/`E`/`G`/`R`/`T`
3. Every ID that answers is listed on `/datapoints` with its name (if known) and
   value. The table fills as the data arrive, also during the discovery.

- Answers to the identity letters (`D`/`F`/`H`/`S`/`U`) are text, kept in their
  own list at the end (up to 31; a text repeated by the same letter only once)
  and never offered to Home Assistant.
- IDs that only repeat another one are left out.
- On a board that is only read ([Clima600](clima600.md)), so are unnamed settings
  and unnamed values that are 0 and never changed.
- The set is remembered in flash with the board identity (also over a firmware
  upload), so after a power cycle it is polled straight away (values unknown
  until the stove answers).
- A different board (new identity, or most stored IDs no longer answering) is
  rediscovered and replaces the set.
- A silent stove only marks the values unknown.
- *Rediscover stove datapoints* on the status page starts a new discovery.

> Seen on one real stove board: it answers 5197 of the 7000 IDs. Its settings
> are B20001–B20197; the read-only IDs are only 256 values, repeated every 256
> IDs, with I4xxxx showing them in binary and I5xxxx times 100. The names in the
> known table do not all fit it: temperatures that change while it heats are at
> J30070–J30073, while J30005, J30006 and J30017 stay 0.

## Watching all endpoints

After each round of Home Assistant values the module reads the next 64 of the
other endpoints (`app/endpoints.c`). For each endpoint that changed it keeps:

- the last 5 different values,
- how often each was seen and since when,
- the number of changes.

Kept in RAM: it survives restarts and uploads, not a power cut (218 values in
total). Boards that repeat their read-only values under several IDs are
recognised; only the first of the repeats is read.

## The `/datapoints` page

### Filters

Every column has a filter (▾ in its heading): text it contains, and the values to
show. The ID column also filters by type: parameters, sensors, outputs, unknown
values and repeats.

### Your own names and selection

- Name an endpoint (128 names, 32 bytes each).
- Choose which ones are offered to ESPHome (1 to 128). The box beside *ESP*
  selects all rows of the current view, as many as ESPHome can take (the page
  says if some were left out), or deselects everything.
- Chosen or named endpoints are enabled in Home Assistant by default.
- *Automatic selection* goes back to the default choice.

Both are kept in flash. Home Assistant is disconnected briefly to read the new list.

### Read and write single values

- The **arrow** icon asks the controller for the value now.
- The **pencil** icon (settings `B…` only) shows the allowed range, asks for
  confirmation, and reads the value back.

The module refuses values outside a known range; for the Clima600 that is the
stricter one of its display and its manual. Settings without a known range can be
written too, after a warning.

Tested on a Clima600 with positive values, which read back as written. Negative
values, and whether a written value survives a power cut, are not tested yet.

### Save and restore all settings

- **Save** reads every setting (`B…`) fresh from the controller into a text file.
- **Restore** accepts only a complete file from a controller with the same
  product code, lists the settings that differ, and writes the ticked ones one by
  one, each read back. Values outside a known range are left out.

Restoring has only been tested in simulation so far.
