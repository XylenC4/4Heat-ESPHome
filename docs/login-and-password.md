# Login and password

[Wiki home](README.md)

Every page, list and upload of the module needs a login. The
[Home Assistant API](home-assistant.md) is protected by its own
[encryption key](home-assistant.md#encryption) instead, once that is turned on
(see [Known issues](known-issues.md)).

## First start

There is no password yet. Every page leads to a page that asks only for a new
password and its repeat (8–32 characters, no spaces). Nothing else works until
it is set, and the browser that sets it is logged in right away.

> ⚠️ Set it right after installing: until then, whoever opens the page first
> chooses it.

The old default `4Heat` is not accepted.

## Logging in

| How | Used by |
|-----|---------|
| `/login` page, then a session cookie (`HttpOnly`, `SameSite=Strict`) | browsers |
| `X-OTA-Password: <password>` header on each request | scripts |

A session ends after 12 h unused, or with *Log out* on the status page.

## Changing the password

On *Firmware update* (`/update`): enter the current password and the new one
twice. Every other session ends.

## Wrong passwords

| Situation | What happens |
|-----------|--------------|
| From one address, the first 5 wrong passwords | answered normally |
| Each further one | that address waits 30 s, doubled with each mistake, at most 1 h |
| More than 30 wrong ones in 10 min, from anywhere | all password checks stop for 10 min |

Browsers that are already logged in keep working during a lockout. A correct
password clears the count of that address.

The password is kept in flash as a salted SHA-256, never in plain text. A
password stored by 1.13 (in plain text) is still accepted.

## Forgot the password?

- **Setup hotspot:** double-press reset. The hotspot's login page links to
  *Firmware update*, where a new password can be set without the old one.
- **Over SWD:** erasing the row `0x3E800`–`0x3E8FF` clears the password, and the
  module starts with the first-start page again. With the
  [ESP32 SWD bridge](esp32-swd-bridge.md): `POST /flash?addr=0x3E800` with 256
  bytes of `0xFF`. Tested on the module.
