# Momentum on the LilyGo T-Embed CC1101 Plus

ESP-IDF project for the ESP32-S3 port. Background, hardware facts and the overall plan are in
[`documentation/porting/t-embed-cc1101-plus`](../../documentation/porting/t-embed-cc1101-plus/README.md).

**Status: Phase 6.** Besides the desktop, menus, settings, archive, asset packs, sound and LEDs, the
Sub-GHz, Infrared, NFC and Bad KB apps work on the board, and the RPC protocol over USB. Sub-GHz and
infrared were tested with real signals (a car key over Sub-GHz, a Samsung TV over infrared). The nRF24 and U2F
are missing.

**New:** Bluetooth and external apps. External apps run from the SD card. Bluetooth starts, advertises and
sends beacons, but **no phone or computer has been paired with it yet**.

**Newest:** native Wi-Fi Marauder on the board's own ESP32-S3 radio (see below). It builds but has **not
been tried on the board yet**.

See [`docs/decisions.md`](docs/decisions.md) and [`docs/bringup.md`](docs/bringup.md).

## Install without building

The [web flasher](https://kur00n3k0.github.io/Momentum-Firmware-ESP32/) writes the firmware of the main branch
to the board over USB, from Chrome, Edge or Firefox. It has the files for the microSD card as well. How it is made:
[`web_flasher/README.md`](web_flasher/README.md).

## Setup

ESP-IDF 5.5.x, developed with v5.5.7. v6.0.3 compiles as well but has not been run.

```sh
git clone --depth 1 -b v5.5.7 --recursive --shallow-submodules \
    https://github.com/espressif/esp-idf.git ~/esp/esp-idf
cd ~/esp/esp-idf
./install.sh esp32s3
python tools/idf_tools.py install qemu-xtensa   # only for running without the board
. ./export.sh
pip install pillow heatshrink2 colorlog         # for the icons and animations of Momentum
```

ESP-IDF 5.5 uses the first `python3` in `PATH`. If that one is too new for its packages, put another
one first.

## Build and run

`tools/build.sh <variant> [idf.py arguments]` builds into `build/<variant>`. A variant is
`sdkconfig.defaults` plus the overlays joined with `+`.

| Variant | Purpose |
| --- | --- |
| `board` | The firmware |
| `board+overlay` | The firmware, but writes to the microSD card stay in RAM and are lost at restart (up to 2 MB) |
| `board+unit_tests` | The firmware with the unit tests, see below |
| `hwdiag` | Hardware diagnostics for Phase 0 |
| `smoke` | Furi smoke test, repeated for one hour |
| `smoke+qemu+quick` | Smoke test for the emulator, 45 s |
| `crashtest+qemu` | `furi_check` → panic → reboot, for the emulator |

```sh
# Emulator
tools/build.sh smoke+qemu+quick && tools/qemu_run.py build/smoke+qemu+quick
tools/build.sh crashtest+qemu && \
    tools/qemu_run.py build/crashtest+qemu --expect "CRASHTEST PASS" --allow-crash

# Board: firmware, then animations and asset packs for the microSD card
tools/build.sh board -p /dev/ttyACM0 flash
ninja -C build/board resources
tools/sd_sync.py /dev/ttyACM0 build/board/resources /ext --backup replaced-files

# Commands and screenshots over USB
tools/cli.py /dev/ttyACM0 "loader open About" "input send ok short" --screen about.png

# Diagnostics
tools/build.sh hwdiag -p /dev/ttyACM0 flash
tools/hwdiag.py /dev/ttyACM0 0
```

If the board does not show up as a serial port, hold the encoder button (BOOT) while plugging it in.

The firmware writes to the card: it converts old settings in `/ext/.int` at the first start. Use
`board+overlay` to try it on a card that must not change.

## Controls

| Action | Key |
| --- | --- |
| Turn | Up, Down |
| Push | Ok |
| Side button | Back |
| Push and turn | Left, Right |

Common screens do not need push and turn: in dialogs turning selects a button and pushing presses it, in
settings a push starts and ends changing a value, on the keyboard turning walks through all keys, and
main menus with one row turn sideways.

## LED ring

Settings -> LCD and Notifications: "LED Ring" is off or a color, "LED Brightness" has ten steps. The ring
shows that color steadily and never blinks. Notifications and charging do not change it, unlike the status
LED of the Flipper.

## External apps

`.fap` files for the Flipper are ARM code, the loader rejects them with "HW Target Mismatch". There are two ways:

- The [app converter](https://kur00n3k0.github.io/Momentum-Firmware-ESP32/apps/), a web page ([how it works](app_converter/README.md)), turns them into files that run here. No source code or
  compiler needed. The ARM code gets interpreted, so calculations are slower.
- From source most of them only have to be built again:

```sh
tools/build.sh board                       # first, the apps are built for this firmware
tools/faps.py                              # all apps of the repository, half a minute
tools/faps.py tetris ../my_app             # or some, by appid or folder
tools/sd_sync.py /dev/ttyACM0 build/faps/sdcard /ext
```

143 of the 267 apps in `applications/external`, `system` and `examples` are built, among them the JavaScript
runner and the Bluetooth remote. Four are left out because of bugs of their own that crash this port. The
others need something that this board does not have: free GPIO pins, a UART, 125 kHz RFID, iButton, the
ST25R3916, the key store or registers of the STM32. `tools/faps.py` lists them with the reason.

118 of them were started and closed on the board, which says little about what they do after that. An app
with many files unpacks them at the first start, Metroflip needs one and a half minutes for it.

## Bluetooth

Off by default, like on the Flipper: Settings -> Bluetooth. The mobile app, Bad KB over Bluetooth, the
remote and beacons use it. The radio only starts when one of them advertises, and stops with the last one.
There is no radio test (`bt tx_carrier` and so on).

## Wi-Fi (Marauder)

The board's own ESP32-S3 radio runs the `[ESP32] WiFi Marauder` app, so no second ESP32 is needed.
A backend in the firmware speaks the esp32_marauder text protocol on `esp_wifi`, and a virtual
serial channel connects the unchanged app to it ([`docs/decisions.md`](docs/decisions.md) 28). Build
and copy it like any external app:

```sh
tools/build.sh board                       # the firmware now carries the Wi-Fi backend
tools/faps.py esp32_wifi_marauder
tools/sd_sync.py /dev/ttyACM0 build/faps/sdcard /ext
```

Open it from the apps menu (GPIO/ESP). This covers the core features: scan APs, discover
stations while sniffing, list and select targets, build an SSID list, deauthenticate (broadcast,
one channel, or manual source/destination), beacon spam (SSID list, random, the scanned APs or
the built-in Rickroll), probe-request flood, raw and PMKID packet capture saved as pcap, set the
channel and stop. The other menu entries (BLE spam, airtag, GPS wardriving, the evil portal, ping
and port scans, joining a network) answer with a notice that says why.

Only the Marauder app drives the radio. Other apps that ask for a serial port get a channel that
is not connected to anything, so opening Evil Portal or the CO2 logger no longer brings up Wi-Fi
behind your back.

Wi-Fi and Bluetooth do not run together (no coexistence, single core): the radio starts when the
app opens and stops when it closes, and each refuses to start while the other runs. Only
use it on networks you are allowed to test. On the board the app opens, the radio comes up and
an AP scan finds networks (40 seen); the attacks and the capture are untried. The logic without
the radio is covered by a host test, `tools/test_marauder_protocol.py`; the board results,
including the memory limits it showed, are in [`docs/bringup.md`](docs/bringup.md).

## Sub-GHz region

The radio only receives until a region is set. Choose the one you are in with the CLI command `region`,
the choice survives restarts. It decides which frequencies may be transmitted on.

## NFC

The PN532 is not the chip of the Flipper, so the app offers less:

| | |
| --- | --- |
| Reading | ISO14443A cards: Mifare Classic with dictionary, Ultralight, NTAG, DESFire, bank cards and so on. No type B, FeliCa or ISO15693 |
| Writing | Offered for Mifare Classic, Ultralight, NTAG and Type 4, **not tested** |
| Emulation | NTAG/Ultralight and Type 4, read only. The UID always has four bytes and starts with `08`, the emulation screen shows it. No Mifare Classic, no "Emulate UID", no "Extract MFC Keys" |

Readers that check the UID do not accept an emulated card.

## Unit tests

```sh
tools/build.sh board+unit_tests -p /dev/ttyACM0 flash
ninja -C build/board+unit_tests resources
tools/sd_sync.py /dev/ttyACM0 build/board+unit_tests/resources /ext --backup replaced-files
tools/cli.py /dev/ttyACM0 "unit_tests test_nfc"
```

Besides those of Momentum there are `test_loopback` (Sub-GHz without radio), `test_loopback_ir`,
`test_usb` and `test_nfc`. The ones that fail for reasons outside of the port are listed in
[`docs/bringup.md`](docs/bringup.md).

## Good to know

- After `exit` in the CLI there is no new prompt until the USB cable has been plugged in again. The
  serial port of the ESP32-S3 does not tell the firmware that a program has opened it.
- While Bad KB runs, the board is a keyboard and the serial port is gone. It returns afterwards.
- The shortcut "Left" on the desktop opens the clock app, which is not included. Set another one in
  the settings of the desktop.

## After a crash

The CLI command `crash` shows why the board has started and the last stored crash, `crash clear` forgets
it. For the complete backtrace with all threads, use the ELF file of the same build:

```sh
esptool --port /dev/ttyACM0 read-flash 0xfa0000 0x10000 core.bin
python -m esp_coredump --chip esp32s3 info_corefile --core core.bin --core-format raw \
    build/board/momentum_tembed.elf
```

## Layout

| Path | Contents |
| --- | --- |
| `components/furi` | The shared `furi/core` sources plus `port/`, replacements for the files tied to Cortex-M, and `compat/`, headers that stand in for CMSIS and the upstream FreeRTOS paths |
| `components/furi_hal_tembed` | HAL and `board_pins.h` |
| `tools/faps.py`, `tools/fap_compat.h` | Build of external apps |
| `app_converter/` | Web page that converts apps built for the Flipper |
| `web_flasher/` | Web page that installs the firmware, what both pages share, and the script that puts the web site together |
| `components/momentum` | Services, libraries and apps of Momentum compiled in place, their generated tables and assets, and the CLI commands |
| `main` | Boot flow, smoke test, diagnostics |

Components built from Momentum sources call `momentum_component()` from the top level
`CMakeLists.txt`. It force-includes `furi_port_prefix.h`, which gives `malloc` the Furi behaviour
(zeroed, never NULL) without changing it for ESP-IDF.
