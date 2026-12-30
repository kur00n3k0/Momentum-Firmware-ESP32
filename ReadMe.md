# Momentum Firmware — T-Embed CC1101 Plus port

> **Unofficial fork.** This repository is **not** the official Momentum Firmware and is **not**
> affiliated with, endorsed by, or supported by the Momentum team ([Next-Flip](https://github.com/Next-Flip/Momentum-Firmware))
> or [Flipper Devices](https://flipperzero.one/). It is a personal fork whose purpose is to port
> Momentum to a **different, non-Flipper board**: the [LilyGo T-Embed CC1101 Plus](https://lilygo.cc/products/t-embed-cc1101-plus)
> (ESP32-S3).
>
> For the real firmware on a real Flipper Zero, use the official project:
> **<https://github.com/Next-Flip/Momentum-Firmware>**. Do not report problems with this fork to
> the Momentum team, and do not report this fork's issues as theirs.

## What this fork adds

The upstream Momentum code is kept intact and still targets the Flipper Zero (STM32WB55). On top
of it, this fork adds a separate port that runs Momentum's services, libraries and core apps on the
**ESP32-S3** of the LilyGo T-Embed CC1101 Plus, with a new hardware layer in place of the
Flipper's. The board is not a Flipper Zero: different CPU, radios, display and buttons.

All of the port lives under [`ports/t-embed-cc1101-plus/`](ports/t-embed-cc1101-plus/README.md). It
is a standalone ESP-IDF project that references the shared sources in place; it does not use `fbt`.

**Status (phases 0–6 of the plan):** the desktop, menus, settings, archive, asset packs, sound and
LEDs run on the board, together with the Sub-GHz, Infrared, NFC and Bad KB apps and the RPC protocol
over USB. Sub-GHz and Infrared have been verified with real signals (a car key, a Samsung TV remote);
NFC uses a PN532 and therefore offers a subset of the Flipper's capabilities. Bluetooth, the nRF24,
U2F and external apps (`.fap`) are not ported yet.

See the port's own documentation for details, limits and test results:

- [`ports/t-embed-cc1101-plus/README.md`](ports/t-embed-cc1101-plus/README.md) — build, flash, use
- [`ports/t-embed-cc1101-plus/docs/decisions.md`](ports/t-embed-cc1101-plus/docs/decisions.md) — why things were done this way
- [`ports/t-embed-cc1101-plus/docs/bringup.md`](ports/t-embed-cc1101-plus/docs/bringup.md) — hardware bring-up and test results
- [`documentation/porting/t-embed-cc1101-plus/`](documentation/porting/t-embed-cc1101-plus/README.md) — hardware dossier and the overall plan

## Building

### The T-Embed CC1101 Plus port (ESP32-S3)

To install it without building, use the [web flasher](https://kur00n3k0.github.io/Momentum-Firmware-ESP32/). The same site
[converts apps](https://kur00n3k0.github.io/Momentum-Firmware-ESP32/apps/) made for the Flipper Zero.

Requires ESP-IDF 5.5.x. Full instructions are in the
[port README](ports/t-embed-cc1101-plus/README.md); in short:

```bash
cd ports/t-embed-cc1101-plus
tools/build.sh board -p /dev/ttyACM0 flash
```

### The Flipper Zero firmware (unchanged upstream build)

This fork can still build the original Momentum firmware for a Flipper Zero, exactly as upstream:

```bash
git clone --recursive --jobs 8 https://github.com/kur00n3k0/Momentum-Firmware-ESP32.git
cd Momentum-Firmware-ESP32
./fbt flash_usb_full      # build and flash to a connected Flipper Zero
```

To install the official Momentum firmware on a Flipper Zero, prefer the official releases and
Web Updater from the [upstream project](https://github.com/Next-Flip/Momentum-Firmware) instead of
this fork — this fork publishes no Flipper releases.

## Credits and license

This project would not exist without the work it is built on:

- **[Momentum Firmware](https://github.com/Next-Flip/Momentum-Firmware)** by the Next-Flip team — the firmware this fork is derived from.
- **[Unleashed](https://github.com/DarkFlippers/unleashed-firmware)** and the **[Official Flipper Zero firmware](https://github.com/flipperdevices/flipperzero-firmware)** — which Momentum itself builds upon.

All upstream code remains under its original licenses; this repository is licensed under the
**GNU General Public License v3.0** (see [`LICENSE`](LICENSE)). The Momentum and Flipper names and
logos belong to their respective owners and are used here only to describe what this fork is based
on, not to imply any endorsement.

**Support the official Momentum firmware:** if you enjoy Momentum, support the team behind it (not
this fork) — [Ko-fi](https://ko-fi.com/willyjl) · [PayPal](https://paypal.me/willyjl1) · BTC
`1EnCi1HF8Jw6m2dWSUwHLbCRbVBCQSyDKm`. These channels belong to the Momentum team; donations go to
them, not to this fork.

### Reference material used for the port

The port was written against public documentation and example code for the board. Bruce, the Sor3nt
ESP32 port and libnfc were consulted as **sources of facts only** (pin maps, register addresses,
sequences); no code was copied from them. Details are in
[`documentation/porting/t-embed-cc1101-plus/references.md`](documentation/porting/t-embed-cc1101-plus/references.md).
