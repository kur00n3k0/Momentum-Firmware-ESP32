# App converter

A web page that converts apps for the Flipper Zero (`.fap`, `.fal`) so that they run on this port. It works in the
browser: no server, no compiler, no source code, and the files are not uploaded.

The page is `web/`, static files. The scene, the styles and the fonts come from the
[web flasher](../web_flasher/README.md), both pages are one site. To try it here:

```sh
../web_flasher/build.py ../build/site
python3 -m http.server -d ../build/site    # then open http://localhost:8000/apps/
tools/convert.mjs snake.fap out.fap        # the same without a browser, needs Node.js 22
tools/convert.mjs sdcard/apps out          # or a folder
```

## Publishing on GitHub Pages

`.github/workflows/t-embed-cc1101-plus.yml` publishes the page together with the [web flasher](../web_flasher/README.md)
after each push to the default branch that changes the port, once all tests have passed. GitHub has to allow this once:
in the settings of the repository under Pages, set the source to "GitHub Actions". The address is then
`https://<owner>.github.io/<repository>/apps/`.

## What can be converted

131 of the 258 apps in the release mntm-012, and 81 of its 116 plugins. The others are refused, with the reason: they
need free GPIO pins, a UART, 125 kHz RFID, iButton, the key store or registers of the STM32, or read structures of
the firmware that are different here.

Differences to an app built with `tools/faps.py` of the port, which is the better choice if there is source code:

- Calculations are slower, the code is interpreted. Everything the firmware does (drawing, files, radio) is not.
- About 35 KB more memory per app.
- Pins driven by the app itself have no exact timing.

Apps have to be built for API 87. For another version the page shows a warning, they may crash.

## How it works

The ARM code is not translated but stays in the file, together with an interpreter. For the firmware the result is an
ordinary app for the ESP32-S3, the firmware needs no change.

| | |
| --- | --- |
| `runtime/arm.c` | Interpreter for Thumb-2 with the FPU, what a Cortex-M4 has |
| `runtime/bridge.c`, `entry.S` | Calls between app and firmware, in both directions |
| `web/converter.js` | Reads the ARM file, links its sections and writes the new file |
| `web/data.js` | Generated: the compiled runtime, and what is known about each function of the firmware |

Every function of the app gets a stub of 12 bytes that starts the interpreter. All function pointers of the app point
to these stubs, so the firmware can call them like its own. The other way, most functions are called by copying the
arguments. `web/data.js` describes the exceptions, which `tools/build_data.py` finds by comparing the debug
information of both firmwares:

- floats, structures as arguments or results, `printf` and the like
- structures and enumerations with another layout, enumerations have one byte in ARM code
- enumerations with other values, such as the modulations for Sub-GHz
- callbacks that get such arguments
- pins: apps write to the port registers directly, the interpreter does it with functions of the firmware

The release firmware of the Flipper ignores some mistakes that end in a crash here, such as releasing the mutex of
another thread. The bridge ignores them as well, look for `SPECIAL_` in `bridge.c`.

## Changes

`web/data.js` depends on the interface of the firmware (`targets/f7/api_symbols.csv`), the types in its headers and
`runtime/`. After a change there:

```sh
../tools/build.sh board
tools/build_data.py path/to/firmware.elf
```

This needs an activated ESP-IDF environment. `firmware.elf` is the firmware of the Flipper, it is in
`flipper-z-f7-sdk-*.zip` of the Momentum release with the same API version. The tests fail if `data.js` does not fit
the interface or the runtime. They can not notice changed structures.

## Tests

```sh
node --test test/converter.test.mjs        # the converter
test/interpreter/run.sh                    # random instructions, compared with QEMU
```

`test/app/test_app.fap` is an app for the Flipper that checks the calls to the firmware. Convert it, start it on the
board, and it shows how many checks passed. `test/app/build.py` builds it again.

The converted apps of mntm-012 were started and closed in QEMU, with the services of the firmware but without radio,
Bluetooth and USB. Where there was a native build to compare with, the
screens were the same, apart from random numbers, times and versions.
