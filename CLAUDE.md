# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project summary

Momentum Firmware is a custom firmware for the Flipper Zero (STM32WB55, Cortex-M4F, FreeRTOS), derived from the official firmware and incorporating features from Unleashed and the former Xtreme firmware. It is written in C (`gnu2x`) and C++20 (no RTTI, no exceptions) and built with SCons through the `fbt` wrapper.

`CONTRIBUTING.md` states that AI-assisted contributions to the upstream project are banned. Do not open pull requests or issues against the upstream project from this workspace.

## Commands

`./fbt` bootstraps a pinned ARM toolchain (downloaded into `toolchain/`, toolchain 12.3/13.2), syncs git submodules, then invokes SCons. It requires a real git checkout: without `.git` it exits, and `FBT_NO_SYNC=1` only skips the submodule sync and that check — the generated version header still requires git metadata. `./fbt -h` lists every target and variable; `./fbt -c` cleans.

### Build

- `./fbt` — default target (`fw_dist`): build firmware and publish to `dist/`
- `./fbt COMPACT=1 DEBUG=0` — release build (defaults in `fbt_options.py`)
- `./fbt DEBUG=1 COMPACT=0` — debug build (`-Og`, `FURI_DEBUG`: logs and `furi_assert`)
- `./fbt updater_package` — self-update `.tgz` package
- `./fbt flash_usb_full` — build, upload and install over USB (includes radio stack and SD resources); `flash_usb` is the minimal variant
- `./fbt FORCE=1 flash` — flash over SWD with an attached probe
- `./fbt cli` — open the device CLI over USB
- `./fbt firmware_all` / `updater_all` — build the basic binary sets

Build configuration lives in `fbt_options.py` (defaults such as `COMPACT`, `DEBUG`, `TARGET_HW`, `FIRMWARE_APPS`, `SKIP_EXTERNAL`, `DIST_SUFFIX`). Put persistent personal overrides in an untracked `fbt_options_local.py`; command-line `VAR=value` overrides both. `fbt` sanitizes the environment for subprocesses — forward extra variables with `--proxy-env=VAR1,VAR2`, and use `--extra-int-apps`/`--extra-ext-apps`/`--extra-define` to force additional apps or defines.

### Apps (FAPs)

- `./fbt faps` / `./fbt fap_dist` — build all external/plugin apps
- `./fbt fap_<appid>` — build one app by its manifest `appid`
- `./fbt build APPSRC=applications_user/my_app` — build one app from a source path
- `./fbt launch APPSRC=applications_user/my_app` — build, upload and run over USB
- `./fbt fap_deploy` — upload all built FAPs

### Lint and format

- `./fbt format` / `./fbt lint` — clang-format (uses `.clang-format`)
- `./fbt format_py` / `./fbt lint_py` — black for Python, SCons files and manifests
- `./fbt format_img` / `./fbt lint_img` — image assets (bit depth, metadata)
- `./fbt format_all` / `./fbt lint_all` — all of the above
- `ARGS="..."` is forwarded to the underlying tool, e.g. `./fbt format ARGS="applications/main/nfc/nfc_app.c"`

### Assets and IDE

- `./fbt icons proto dolphin_internal dolphin_blocking dolphin_ext resources` — compile image/animation/protobuf/assets
- `./fbt vscode_dist` (optionally `LANG_SERVER=clangd`) — generate `.vscode` from `.vscode/example`; `.clangd` reads `build/latest`, which exists only after a firmware build

### Tests (on-device)

There is no host-side test runner; unit tests run on Flipper hardware.

1. `./fbt FIRMWARE_APP_SET=unit_tests updater_package`
2. Flash the firmware and copy `build/latest/resources` to the SD card.
3. In the CLI: `unit_tests` runs all tests; `unit_tests <test_name>` runs one (e.g. `unit_tests test_varint`).

Test names are the `appid`s of `PLUGIN` apps declared in `applications/debug/unit_tests/application.fam`. Test code and assets live in `applications/debug/unit_tests/tests/<name>/` and `applications/debug/unit_tests/resources/`; the framework is `tests/minunit.h`. Infrared protocol tests use `.irtest` assets. See `documentation/UnitTests.md`.

## Architecture

### Layering

- `furi/` — Furi core, the OS abstraction used by everything: threads, mutexes/semaphores, message queues, event flags, `FuriEventLoop` + timers, pub/sub, records, memory manager, `FuriString`, logging. `furi/furi.h` is the umbrella header apps include.
- `targets/<hw>/furi_hal/` — hardware abstraction (`furi_hal_*`): GPIO, SPI/I2C/UART, timers, NFC/RFID/Sub-GHz radios, BLE, USB, power, RTC, speaker/vibro. Shared declarations are in `targets/furi_hal_include/`.
- `applications/services/` — background services that provide the system API: `gui`, `desktop`, `loader`, `storage`, `dialogs`, `notification`, `power`, `input`, `bt`, `rpc`, `cli`, `dolphin`, `locale`, `region`, `expansion`. They start at boot and publish themselves as records.
- `applications/main|settings|system|debug|examples/` — applications. `applications/external/` is the Momentum-Apps submodule (FAPs); `applications_user/` is the place for local FAPs.
- `lib/` — domain libraries linked into firmware and/or FAPs: `nfc`, `subghz`, `infrared`, `lfrfid`, `ibutton`, `one_wire`, `digital_signal`, `pulse_reader`, `signal_reader`, `flipper_format`, `flipper_application`, `toolbox`, `mjs`, `mbedtls`, `nanopb`, plus vendored third-party code.

### Service access: records and pub/sub

Services are singletons reached with `furi_record_open(RECORD_X)` and released with `furi_record_close` — e.g. `RECORD_GUI`, `RECORD_LOADER`, `RECORD_STORAGE`, `RECORD_DIALOGS`, `RECORD_NOTIFICATION`, `RECORD_DESKTOP`, `RECORD_INPUT_EVENTS`, `RECORD_CLI`, `RECORD_DOLPHIN`. Balances must be exact and done from the same thread. Services also broadcast asynchronous events via `FuriPubSub` (e.g. GUI, loader, input events).

### GUI stack and app pattern

- `Gui` owns view ports; `ViewPort` places a rectangular view on a `GuiLayer` (desktop/window/status bar/fullscreen); `View` implements draw and input callbacks; `ViewDispatcher` switches views and translates input/custom events; `SceneManager` implements screen flow via `on_enter`/`on_event`/`on_exit` handler tables.
- Small apps use `ViewHolder` (a single view, no dispatcher). Multi-screen apps use `ViewDispatcher` + `SceneManager`.
- Reusable screens live in `applications/services/gui/modules/` (`submenu`, `menu`, `widget`, `popup`, `loading`, `dialog_ex`, `text_input`, `text_box`, `byte_input`, `number_input`, `variable_item_list`, `button_menu`, `button_panel`, `file_browser`, `empty_screen`, …). Custom rendering uses `Canvas` (`canvas_draw_*`, `canvas_set_font`) inside a custom `View`.
- Conventional app layout: `application.fam`, `<app>.c` (entry point + app struct), `<app>_i.h` (shared internal state), `<app>_custom_event.h` (custom event enum), `scenes/` (scene handlers and `<app>_scenes[]` tables), `views/`, `helpers/`, `resources/`, `icon.png`. Headers intended for FAP/SDK use must be listed in the manifest's `sdk_headers`.
- Custom events flow through `view_dispatcher_send_custom_event` → `ViewDispatcher` callback → `scene_manager_handle_custom_event`; back navigation goes through `scene_manager_handle_back_event`.

### Manifests and firmware app sets

- Every component has an `application.fam` containing an `App(...)` call (schema in `scripts/fbt/appmanifest.py`, docs in `documentation/AppManifests.md`). Mandatory: `appid` and `apptype`.
- Key app types: `SERVICE`, `SYSTEM`, `APP`, `SETTINGS`, `DEBUG`, `PLUGIN`, `EXTERNAL` (FAP), `MENUEXTERNAL` (FAP listed in the main menu), `METAPACKAGE` (bundle via `provides`), `STARTUP` (boot hook).
- Firmware contents are defined by the `FIRMWARE_APPS` map in `fbt_options.py`; select a set with `FIRMWARE_APP_SET=default|unit_tests|unit_tests_min`. Bundles such as `basic_services`, `main_apps`, `settings_apps`, `system_apps` pull components in through `requires`/`provides`.
- To add a built-in app to the firmware, add its `appid` to the `provides` list of the right bundle (`applications/services/application.fam`, `applications/main/application.fam`, `applications/settings/application.fam`, …) or directly to a `FIRMWARE_APPS` set; an app that is not registered is not built into firmware.
- Manifests are Python code evaluated by the build system; keep them declarative. `fbt` compiles the selected manifests into the generated app tables (`FLIPPER_SERVICES`, `FLIPPER_APPS`, … declared in `applications/services/applications.h`) that the kernel and loader consume.

### FAPs, API surface and compatibility

- External apps are `.fap` ELFs loaded into RAM by the loader. They can only reference symbols exported in `targets/<hw>/api_symbols.csv`.
- `fbt` manages the API version. When exported headers change it adds `?` entries and refuses to build until each is changed to `+` (exported) or `-` (hidden). Removing an existing `+` requires a manual major-version bump; additions bump the minor version automatically.

### Hardware targets

- `targets/f7` — Flipper Zero. `targets/f18` inherits f7 and excludes the radio/NFC modules (different board); it is not a Flipper Zero.
- `target.json` defines include paths, linker scripts, the SDK symbol file, linked libraries, and inherited exclusions. Select with `TARGET_HW=7|18`.

### Momentum-specific code

- `lib/momentum/` is the vendor layer: the global `momentum_settings` struct persisted at `INT_PATH(".momentum_settings.txt")` and saved via `momentum_settings_save()`; asset-pack loading from `EXT_PATH("asset_packs")`; name spoofing (`namespoof_*`). `applications/main/momentum_app` is the on-device settings UI.
- `assets/packs/` holds bundled asset packs (`Anims`, `Icons`, `Fonts`) that override built-in assets at runtime; format in `documentation/file_formats/AssetPacks.md`.
- `applications/services/region` implements Sub-GHz regional rules; `applications/services/expansion` manages external-module GPIO/interface configuration.

### Assets

- Sources live in `assets/` (icons, dolphin animations, protobuf, slideshow, packs). They are compiled at build time into generated C/H (e.g. `assets_icons.h`) and SD resources under `build/`.
- Naming is `NAME_VARIANT_SIZE` (e.g. `I_Sub1ghz_14`, `A_Momentum_14`); icons get an `I_` prefix, animations `A_`. Icons/dolphin frames are 1-bit PNGs; animated icons are multi-frame.
- Per-app images go in the folder named by `fap_icon_assets`, producing `<appid>_icons.h`. A FAP icon is a 10×10 1-bit PNG referenced by `fap_icon`.

### JavaScript apps

`applications/system/js_app` embeds the mjs engine and runs `.js` apps from the SD card. The TypeScript definitions in `applications/system/js_app/packages/fz-sdk` (`.d.ts`) are the authoritative API; examples are in `applications/system/js_app/examples/apps/Scripts`. The hand-written docs under `documentation/js/` may lag behind.

## Conventions and invariants

- `CODING_STYLE.md`: PascalCase type names, snake_case functions, file/package names prefix their types and functions; `_alloc`/`_free` suffixes for constructors/destructors. 4-space indentation, no tabs, 99-column limit (enforced by `.clang-format`). Run `./fbt format` before committing; Python uses black (`./fbt format_py`).
- Prefer Furi primitives over raw FreeRTOS; use `FuriString` instead of ad-hoc buffers and `FlipperFormat`/`Storage` for files (formats in `documentation/file_formats/`).
- `furi_assert` is compiled out of release builds — use it only for invariants; `furi_check`/`furi_crash` always fire (`documentation/FuriCheck.md`).
- C++ entry points must be declared `extern "C"` because their names are mangled.
- Internal headers use the `_i.h` suffix; only headers listed in a manifest's `sdk_headers` are exposed to FAPs.
- Builds use `-Werror` with `-Wdouble-promotion`, `-Wundef`, `-Wredundant-decls`; the target is single-precision Cortex-M4F, so avoid accidental doubles.
- Do not edit generated output in `build/` or `dist/`.

## Where to read more

- `documentation/fbt.md` — build system, all targets and options
- `documentation/AppManifests.md`, `documentation/AppsOnSDCard.md` — app and FAP development
- `documentation/HardwareTargets.md` — target definitions
- `documentation/UnitTests.md` — test app and adding tests
- `assets/ReadMe.md` — asset naming and compile targets
- `documentation/file_formats/`, `documentation/js/`, `documentation/doxygen/`
