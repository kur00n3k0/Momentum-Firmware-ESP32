# Momentum on the LilyGo T-Embed CC1101 Plus

ESP-IDF project for the ESP32-S3 port. Background, hardware facts and the overall plan are in
[`documentation/porting/t-embed-cc1101-plus`](../../documentation/porting/t-embed-cc1101-plus/README.md).

**Status: Phase 3.** The desktop, menus, settings, archive, lock screen, asset packs, sound and LEDs work
on the board. The radios, infrared, NFC, Bluetooth, USB devices other than the serial port, and external
apps (`.fap`) do not yet. Opening a file that needs one of them shows "App Not Found".
See [`docs/decisions.md`](docs/decisions.md) and [`docs/bringup.md`](docs/bringup.md).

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
| `components/momentum` | Services, libraries and apps of Momentum compiled in place, their generated tables and assets, stubs for services that are missing, and the CLI commands |
| `main` | Boot flow, smoke test, diagnostics |

Components built from Momentum sources call `momentum_component()` from the top level
`CMakeLists.txt`. It force-includes `furi_port_prefix.h`, which gives `malloc` the Furi behaviour
(zeroed, never NULL) without changing it for ESP-IDF.
