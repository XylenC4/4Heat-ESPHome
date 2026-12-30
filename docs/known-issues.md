# Known issues

[Wiki home](README.md)

## Security

- **The password is only as private as the network.** The pages are plain HTTP,
  so the password and the session cookie travel unencrypted. SWD access
  (with any programmer or the [ESP32 bridge](swd-debugging.md#esp32-swd-bridge-swd-over-wi-fi)) bypasses it.
- **Without [encryption](home-assistant.md#encryption) the Home Assistant API
  (port 6053) has no password**: whoever reaches it sees the selected values,
  can write the settings Home Assistant may write, and can turn the web server
  off. Encryption is off until it is turned on.
- **A lockout is per address and for all addresses together**: someone on the
  network who keeps guessing can keep the login closed for others for up to 10
  min at a time (logged-in browsers keep working).

## Wi-Fi

- **Wi-Fi chip degrades after a connection flood while the core is stopped**
  (see the [halt table](swd-debugging.md#while-a-debugger-is-connected);
  measured with a test build that stalls the main loop). Two forms:
  - 45 s with new connections every 2 s: the chip refuses every command. The
    link check notices and the module was back ~25 s after the stall (~2 min
    before this check).
  - 2 min with new connections every 10 s: every second page load fails, all of
    them after ~3.5 min. The link check did **not** notice this within the 4.5
    min observed. Cause unknown.
- **A fixed access point is not guaranteed.** The Wi-Fi chip's driver can only be
  told a channel. If several access points of the network share one, the chip
  chooses; the module checks the MAC address and tries again.
- **Aborted downloads:** when a client drops a page while it is being sent, the
  Wi-Fi chip gives the socket to the next connection. If that one comes within
  about 15 ms, the chip puts the unsent piece of the old page before the reply.
  Later connections are fine (measured from 20 ms on). The firmware cannot
  prevent this; loading the page again helps.

## Home Assistant

- Names and the selection of endpoints were tested on the module with a minimal
  ESPHome client, not yet with Home Assistant itself. After renaming, Home
  Assistant may keep the old entity ID.

## Not tested yet

| What | Tested so far |
|------|---------------|
| setting a new password in setup mode without the old one | not on the module |
| `POST /save` (Wi-Fi settings) being ignored outside setup mode | not on the module |
| access point selection | on hardware in automatic mode, two access points on one channel at about −90 dBm (once it needed about 1:45 min to connect); the reboot after 5 min without a connection worked there too |
| a fixed MAC, switching between access points | only in a simulation |
| the link check's "no IP for 5 min" reboot | not at all |
| the server check | against a simulated Wi-Fi chip; not yet seen on the module in a real dropout |
| a hung new version not being started again | only in an emulator |
| restoring all settings | only in simulation |
| writing negative values; a written value surviving a power cut | not yet |
| how each stove board confirms writes; on/off/unblock on older boards | not on a real stove |
| controllers other than the Clima600 | only in simulation |
| update intervals per datapoint | only in simulation |
| bitwise datapoints other than J30016, more than one bitwise datapoint | only in simulation and in Firefox against it |
| probe and listen data kept in the browser (since 1.19) | only in simulation and in Firefox against it |
| 116 KB slots (1.18): going back with 5 presses | only in an emulator; uploads into both slots worked on the module (1.18.1 into BOOT1, 1.19.0 into BOOT0) |
| from 1.15 or older straight to 1.18 | not at all |
