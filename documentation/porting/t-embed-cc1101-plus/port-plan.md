# Port plan — Momentum on the T-Embed CC1101 Plus

**Status:** phases 0 to 6 are implemented. Where the code differs from this plan, `ports/t-embed-cc1101-plus/docs/decisions.md` is right.
**Companion documents:** [`README.md`](README.md), [`hardware.md`](hardware.md), [`bruce-case-study.md`](bruce-case-study.md).

## 1. Goals, non-goals, and success criteria

### 1.1 Goals

1. Boot Momentum on the T-Embed CC1101 Plus and reach the desktop reliably.
2. Preserve the Momentum user experience: desktop, main menu, archive, settings, Momentum app, dialogs, notifications, asset packs.
3. Keep the existing 128×64 logical UI and render it legibly on the 320×170 colour panel.
4. Bring up the hardware that makes Momentum distinctive:
   - Sub-GHz on the onboard CC1101
   - IR transmit/receive
   - microSD storage
   - battery/charger/gauge
   - USB CDC (CLI/RPC) and HID (BadUSB/U2F)
5. Keep the port isolated from the STM32 target so upstream Momentum builds remain untouched.
6. Produce a code base that can be maintained against upstream Momentum without perpetual merge conflicts.

### 1.2 Non-goals for the first usable release

- Full NFC parity (ISO15693, arbitrary emulation, raw framing, mfkey32).
- LF RFID (125 kHz) and iButton/1-Wire.
- BLE (HID, serial, beacon, FindMy).
- Wi-Fi features.
- The ARM `.fap` loader and the 245-app external catalogue.
- Touchscreen support.
- Vibration feedback.
- The Flipper updater/DFU flow.

These are either physically absent or require a separate project-sized effort. Treat them as later phases, not blockers.

### 1.3 Definition of done for the "core" release

- Cold boot to desktop in under 5 seconds with SD inserted.
- Encoder and Back navigate every bundled screen without a dead end.
- Settings and Momentum settings persist across reboot.
- Archive browses `/ext`, opens files, and handles SD removal/reinsertion.
- Battery percentage, charging state, and charge limit are correct.
- Sub-GHz receives and transmits at 315/433/868/915 MHz with the antenna switch selecting the right path.
- IR records and replays a known remote.
- BadUSB enumerates as a HID keyboard and types a script from SD.
- CLI and RPC work over USB CDC.
- Display sleeps, wakes, and the device enters/exits low-power mode without corruption.
- A 24-hour soak test with repeated app launches, SD I/O, and radio use does not crash or leak.

## 2. Design principles

1. **Isolate the port.** All new board code lives under `ports/t-embed-cc1101-plus/` plus a new target definition. Do not fork `furi/`, `lib/`, or `applications/` wholesale.
2. **Reuse portable code.** `lib/subghz`, `lib/infrared`, `lib/nfc` data model, `lib/flipper_format`, `lib/toolbox`, `lib/u8g2`, `lib/mjs`, `lib/nanopb`, `lib/microtar`, and most services are plain C and should compile on Xtensa with minimal changes.
3. **Replace the board, not the product.** Keep the GUI, scenes, app manifests, asset system, and settings model.
4. **Keep a 128×64 logical canvas.** The colour panel is a presentation backend. Do not rewrite every app for 320×170.
5. **One bus manager, one truth.** The shared SPI/I²C buses are owned by the HAL. Drivers never touch pins directly.
6. **Feature-gate the gaps.** NFC, BLE, LF RFID, iButton, FAPs, and the updater are compile-time/target-time options, not half-working code paths.
7. **Internal apps first.** Building apps into the firmware eliminates the Xtensa ELF loader from the critical path.
8. **Measure on hardware.** Every assumption marked **VERIFY** in [`hardware.md`](hardware.md) gets a test before it becomes architecture.

## 3. Target architecture

```
┌─────────────────────────────────────────────────────────────────────┐
│ Momentum applications                                               │
│  desktop, archive, settings, momentum_app, subghz, infrared, ...    │
├─────────────────────────────────────────────────────────────────────┤
│ Momentum services                                                   │
│  gui, loader, storage, dialogs, notification, input, power, cli,    │
│  rpc, dolphin, locale, region, expansion                            │
├─────────────────────────────────────────────────────────────────────┤
│ Furi core                                                           │
│  threads, queues, event loop, timers, records, pub/sub, memmgr,     │
│  FuriString, logging                                                │
├─────────────────────────────────────────────────────────────────────┤
│ Furi HAL — T-Embed backend (new)                                    │
│  display, input, spi, i2c, sd, power, gpio, serial, usb, speaker,   │
│  light, infrared, subghz, nfc, bt, crypto, rtc, flash, random       │
├─────────────────────────────────────────────────────────────────────┤
│ ESP-IDF 5.5-class drivers and FreeRTOS                              │
│  esp_lcd, spi_master, i2c_master, sdspi, gpio, ledc, rmt, i2s,     │
│  tinyusb, nimble, esp_timer, nvs, heap_caps, ota                    │
└─────────────────────────────────────────────────────────────────────┘
```

The important boundary is the Furi HAL. Applications and services should not know whether the display is mono or colour, or whether Sub-GHz is on the same SPI bus as the LCD.

## 4. Build integration

### 4.1 Options

| Option | Description | Pros | Cons | Verdict |
| --- | --- | --- | --- | --- |
| **A. Pure ESP-IDF CMake** | A `ports/t-embed-cc1101-plus/` IDF project compiles selected Momentum sources as components | Native IDF tooling, Kconfig, OTA, `idf.py`; no risk to ARM build | Duplicates app/asset selection outside `fbt`; two build systems | **Start here** |
| **B. `fbt` wrapper around IDF** | `fbt` targets such as `tembed_build` invoke `idf.py`; manifests/assets generated by shared Python | Single developer entry point; reuses Momentum conventions | More glue; `fbt` still owns ARM | **Add after A works** |
| **C. Native `fbt` Xtensa toolchain** | Teach SCons/fbt to cross-compile for ESP32-S3 and link inside the existing firmware pipeline | One build system, one target model | `firmware.scons`, linker scripts, DFU, SDK, and `fbt_tools` are deeply STM32-specific; high risk | **Long-term only, if ever** |

Recommendation: **A now, B later, C only with a strong reason.** Momentum's build system is not the product; the firmware is. Do not spend the first months porting SCons.

### 4.2 How to avoid divergence

- Keep a single **app manifest parser**: import `scripts/fbt/appmanifest.py` (`AppManager`, `FlipperAppType`) from a small port tool. It is designed to work outside SCons (it falls back when `fbt.util` is unavailable).
- Generate the same `applications.c` table the ARM build generates. The port's `tools/gen_apps.py` should read the same `application.fam` files, filter by target `tembed`, and emit the `FLIPPER_SERVICES` / `FLIPPER_APPS` / `FLIPPER_SETTINGS_APPS` arrays.
- Generate assets with the existing `scripts/assets.py` and `scripts/asset_packer.py`. They are host Python; do not reimplement the icon/dolphin/asset-pack formats.
- Keep a port-specific `sdkconfig.defaults` and partition table, not a fork of `fbt_options.py`.

### 4.3 Proposed repository layout

```
ports/t-embed-cc1101-plus/
├── CMakeLists.txt                     # IDF project
├── sdkconfig.defaults
├── partitions.csv
├── main/
│   ├── CMakeLists.txt
│   └── main.c                         # app_main + Furi boot
├── components/
│   ├── furi/
│   │   └── CMakeLists.txt             # wraps ../../../furi
│   ├── furi_hal_tembed/
│   │   ├── CMakeLists.txt
│   │   ├── include/                   # board pins, HAL config headers
│   │   ├── board.c                    # PWR_EN, buses, PMIC, panel, encoder
│   │   ├── display_st7789.c
│   │   ├── input_encoder.c
│   │   ├── spi_bus.c
│   │   ├── i2c_bus.c
│   │   ├── sd.c
│   │   ├── power.c
│   │   ├── subghz_cc1101.c
│   │   ├── infrared_rmt.c
│   │   ├── usb_tinyusb.c
│   │   ├── speaker_i2s.c
│   │   ├── light_ws2812.c
│   │   └── ...
│   ├── momentum_lib/
│   │   └── CMakeLists.txt             # selected ../../../lib sources
│   ├── momentum_services/
│   │   └── CMakeLists.txt             # selected ../../../applications/services
│   ├── momentum_apps/
│   │   └── CMakeLists.txt             # selected ../../../applications/main|settings|system
│   ├── assets_generated/
│   │   └── CMakeLists.txt             # generated assets_icons.c/.h, dolphin, proto
│   └── app_tables/
│       └── CMakeLists.txt             # generated applications.c
├── tools/
│   ├── gen_apps.py
│   └── gen_assets.py
└── docs/
    └── bringup.md
```

ESP-IDF components normally expect sources under the component directory. There are three workable patterns:

1. **Wrapper CMakeLists with absolute source paths.** `idf_component_register(SRC_DIRS ...)` is relative, but `target_sources(${COMPONENT_LIB} PRIVATE ${MOMENTUM_ROOT}/furi/core/thread.c ...)` accepts absolute paths. This is the least invasive.
2. **Symlinks** from the component directory into the repo. Simple, but Windows and archival workflows can be awkward.
3. **Copy-on-configure** into the build directory. Avoids tooling issues but hides the source of truth.

Recommendation: wrapper CMake with explicit `target_sources` lists generated by a script. Keep the lists in `tools/sources.py` so they are reviewable and diffable.

### 4.4 Target naming

Propose the target identifier **`tembed`** (or `tembed-cc1101-plus`). In manifests:

```python
targets=["f7", "tembed"]
```

for apps that are known to work, leaving `targets=["f7"]` for apps that are not.

`fbt` currently accepts `TARGET_HW=7|18`; if option B is implemented, add `tembed` as a string value without disturbing the numeric targets. Under pure IDF, the target tag is only consumed by `gen_apps.py`.

### 4.5 Partition table

16 MB flash gives room for two OTA slots and a small filesystem:

| Name | Type | Size | Purpose |
| --- | --- | --- | --- |
| `nvs` | data/nvs | 24 KB | Wi-Fi/BLE calibration, small settings |
| `otadata` | data/ota | 8 KB | OTA selection |
| `phy_init` | data/phy | 4 KB | RF calibration |
| `ota_0` | app/ota_0 | 6 MB | Firmware slot A |
| `ota_1` | app/ota_1 | 6 MB | Firmware slot B |
| `storage` | data/littlefs | 3.5 MB | Emergency filesystem/logs; not `/int` |
| `coredump` | data/coredump | 64 KB | Crash dumps |

Adjust after measuring the actual image. Momentum's core image is likely 2–4 MB; 6 MB slots leave headroom for built-in apps and assets. `/int` remains on SD as `/ext/.int`, matching upstream.

## 5. Furi core adaptation

This is the most delicate part. Furi is not written for an environment where the scheduler is already running.

### 5.1 Boot flow

Flipper's `targets/f7/src/main.c`:

```
main()
  furi_init()
  furi_hal_init_early()
  boot-mode checks (DFU / update / recovery)
  start "InitSrv" Furi thread -> furi_hal_init(); flipper_init(); furi_background()
  furi_run()  // vTaskStartScheduler(), never returns
```

ESP-IDF's `app_main()` is already a task, so the equivalent is:

```
app_main()
  board_early_init()           // PWR_EN, console/UART, basic clocks
  furi_init()                  // patched to allow a running scheduler
  furi_hal_init_early()        // clocks, I2C/SPI buses, early power
  furi_hal_set_is_normal_boot(true)
  create and start "InitSrv" Furi thread
      -> furi_hal_init()
      -> flipper_init()
      -> furi_background()
  block forever (event group / vTaskSuspend(NULL))
```

There is no DFU/update/recovery branch; ESP-IDF's bootloader and OTA replace them.

### 5.2 Required patches

| File | Current assumption | ESP32 change |
| --- | --- | --- |
| `furi/furi.c` | `furi_init` and `furi_run` assert `xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED`; `furi_run` calls `vTaskStartScheduler()` | Under `FURI_PLATFORM_ESP32`, allow an already-running scheduler and make `furi_run` block instead of starting it |
| `furi/core/thread.c` | `xTaskCreateStatic` for every thread; scheduler-not-started path for driver threads | Keep `xTaskCreateStatic`; ensure `configSUPPORT_STATIC_ALLOCATION`; map Furi priorities to IDF priorities; handle TLS |
| `furi/core/critical.c` | `__disable_irq()` | Use `portENTER_CRITICAL`/`portEXIT_CRITICAL` or `esp_intr` critical sections |
| `furi/core/check.c` | Includes `stm32wbxx.h`; `__disable_irq()` in crash paths; resets via NVIC | Use `esp_restart`, `esp_system_abort`, or a panic handler; remove STM32 includes |
| `furi/core/memmgr_heap.c` | A FreeRTOS heap_4 derivative with STM32 linker symbols and thread tracing | Wrap `heap_caps_malloc/free` (internal RAM by default, PSRAM opt-in) and implement stats; keep the Furi API |
| `furi/core/log.c` | Furi log backend | Route to USB CDC, UART0, or `esp_log`; keep the same formatting |
| `furi/core/rtc` usage | `furi_hal_rtc` backup registers | Use `RTC_DATA_ATTR` retained memory or NVS for boot mode/flags |
| `furi/flipper.c` | Boot logo, storage migration, asset packs, service start | Reuse, but gate SD-dependent steps; no `FURI_RAM_EXEC` updater path |
| `furi/core/thread.c` thread list / `top` CLI | FreeRTOS task queries | IDF FreeRTOS provides compatible APIs; test `top` and `free` |

### 5.3 Scheduler and priority mapping

- ESP-IDF runs the scheduler before `app_main`. Create Furi threads with `xTaskCreatePinnedToCore`.
- Superseded: the port runs on a single core (`CONFIG_FREERTOS_UNICORE`), pinning is not enough. See decision 3 in [`decisions.md`](../../../ports/t-embed-cc1101-plus/docs/decisions.md).
- Furi priorities are small integers (`Idle`, `Low`, `Normal`, `High`, `Init`, `Isr`). Map them to IDF priorities around `tskIDLE_PRIORITY+1..+5`. Do not exceed `configMAX_PRIORITIES`.
- Furi's `furi_thread_join` spins on state; with IDF's scheduler this works, but avoid joining service threads.
- Watchdogs: either feed the task watchdog from a Furi housekeeping timer or disable it for Furi threads. Decide early; a watchdog reset during a long Sub-GHz capture looks like a crash.

### 5.4 Interrupts

Furi drivers call `furi_hal_interrupt_set_isr(FuriHalInterruptIdX, ...)`. Those IDs are STM32 NVIC vectors. The ESP32 port should:

- Define a small target-specific `FuriHalInterruptId` enum for the peripherals that actually need ISRs (GPIO, RMT, I2S, USB, timers).
- Implement `furi_hal_interrupt_set_isr` with `gpio_isr_handler_add`, `rmt_rx_register_event_callbacks`, `i2s_channel_register_event_callbacks`, etc.
- Not attempt to emulate NVIC numbering.

Most ported Flipper drivers will not use this API because their STM32 peripheral code is replaced entirely. Use it only for GPIO buttons/encoder and any shared IRQ line.

## 6. HAL implementation map

The Flipper `furi_hal` layer is roughly 18,500 lines across 52 C files, and the firmware references several hundred distinct `furi_hal_*` identifiers. The table below is the practical breakdown.

| HAL module | Flipper implementation | T-Embed implementation | Effort | Notes |
| --- | --- | --- | --- | --- |
| `furi_hal_gpio` | STM32 LL GPIO | ESP-IDF `gpio` | Low | Direct mapping; input pull-ups and active-low polarity |
| `furi_hal_interrupt` | NVIC IDs and ISR table | `esp_intr_alloc` / peripheral callbacks | Medium | Only for peripherals that still use ISRs |
| `furi_hal_cortex` | CMSIS, PRIMASK, SysTick, delays | `esp_timer`, `portMUX`, `vTaskDelay` | Low | Mostly no-ops or one-liners |
| `furi_hal_clock` | RCC clock tree | `esp_clk` / `rtc_clk` | Low | CPU frequency, peripheral clocks |
| `furi_hal_dma` | STM32 DMA channels | GDMA / SPI DMA / RMT | Medium | Most drivers should use IDF DMA directly; keep API for ported code |
| `furi_hal_bus` | Peripheral clock gating | No-op | Low | |
| `furi_hal_os` | FreeRTOS glue, tick, idle | IDF FreeRTOS | Low/Medium | Tick rate, idle hook, scheduler state |
| `furi_hal_random` | STM32 RNG | `esp_random` | Low | |
| `furi_hal_rtc` | RTC backup domain | `RTC_DATA_ATTR` + NVS | Medium | Boot mode, flags, time; survives reset but not power loss |
| `furi_hal_flash` | Internal flash driver | NVS / partition API | Medium | Used for settings and internal data; map carefully |
| `furi_hal_power` | BQ25896 + BQ27220 over dedicated I²C | Same drivers over shared I²C | Medium | Battery profile, locking, deep sleep, OTG |
| `furi_hal_spi` | Two buses (R and D), LL SPI + DMA | One `spi_master` host, per-device handles | High | The central bus problem |
| `furi_hal_i2c` | Two buses, LL I²C | One `i2c_master` bus, shared | Medium | Locking, clock stretching, timeouts |
| `furi_hal_sd` | SDMMC/SDIO block API | SDSPI block API | Medium | Reuse FatFS and `storage_ext.c` |
| `furi_hal_adc` | STM32 ADC channels | `esp_adc` oneshot/continuous | Low | Battery via gauge, not ADC |
| `furi_hal_serial` | USART + DMA, serial control | IDF UART + USB CDC | Medium | CLI, expansion, GPS |
| `furi_hal_usb` | `libusb_stm32`, `usbd_device` | TinyUSB | High | CDC, HID, U2F, optional CCID |
| `furi_hal_speaker` | PWM piezo | I²S tone generator | Medium | Volume, acquire/release, notifications |
| `furi_hal_light` | LP5562 RGB + backlight | WS2812 ring + LCD backlight | Medium | Map channels, sequences, current limits |
| `furi_hal_vibro` | Vibration motor GPIO | No-op (or LED hint) | Low | Hardware absent |
| `furi_hal_infrared` | Timer + DMA TX/RX | RMT TX/RX | Medium | Carrier, capture, timeout |
| `furi_hal_subghz` | CC1101 state machine, DMA, timers | New `SubGhzDevice` backend | High | Reuse protocol stack and register driver |
| `furi_hal_nfc` | ST25R3916 register-level | PN532 high-level subset | Very high | Not a drop-in; see §12 |
| `furi_hal_bt` | STM32WB coprocessor stack | NimBLE | Very high | Defer |
| `furi_hal_crypto` | STM32 AES/SHA + key storage | mbedTLS / ESP accelerators + NVS | Medium | Key storage semantics differ |
| `furi_hal_version` / `info` | OTP, factory data | eFuse MAC, flash size, board constants | Low | Device name, serial, color |
| `furi_hal_region` | Region rules | Reuse logic | Low | Sub-GHz legal limits |
| `furi_hal_debug` | SWD/debug | JTAG/USB serial | Low | |
| `furi_hal_ibutton` | 1-Wire | No hardware; external GPIO possible | Low | Disable app |
| `furi_hal_rfid` | 125 kHz analog front end | No hardware | N/A | Disable app |

## 7. Display backend

### 7.1 Keep the logical canvas

Momentum's `Canvas` is a u8g2 128×64 1-bit buffer:

- `canvas.c` calls `u8g2_Setup_st756x_flipper(...)`.
- `u8g2_m_16_8_f()` allocates 16×8 tiles = 128×64 pixels.
- Buffer layout is `u8g2_ll_hvline_vertical_top_lsb`: byte `(y/8)*128 + x`, bit `y & 7`.
- `canvas_commit()` calls `u8g2_SendBuffer(&canvas->fb)` and then publishes the same buffer to callbacks (RPC/screen streaming).

Keep all of that. Only the flush path changes.

### 7.2 Introduce a display HAL seam

Add a small board-facing API, implemented per target:

```c
void furi_hal_display_init(void);
void furi_hal_display_commit(const uint8_t* buffer, size_t size);
void furi_hal_display_set_power(bool on);
void furi_hal_display_set_backlight(uint8_t brightness); // 0..255
```

- On STM32, these wrap the existing u8g2 ST756x calls.
- On ESP32, they drive an `esp_lcd` ST7789 panel.
- `canvas_init()` calls `furi_hal_display_init()` and stops calling `u8g2_InitDisplay`/`u8g2_SendBuffer` directly.
- `canvas_commit()` calls `furi_hal_display_commit(canvas_get_buffer(), canvas_get_buffer_size())`.

This is a small upstreamable refactor and avoids scattering `#ifdef` through `canvas.c`.

### 7.3 Conversion and scaling

Panel: 320 × 170 landscape (170 × 320 native, rotated 90°).

| Scale | Content size | Margins | Quality | Recommendation |
| --- | --- | --- | --- | --- |
| 2× | 256 × 128 | 32 px left/right, 21 px top/bottom | Pixel-exact, crisp | Rejected after a test on the device: the picture is too small |
| 2.5× | 320 × 160 | 0 px left/right, 5 px top/bottom | Crisp with the rule below | **Used** |

Conversion for 2.5×, two source pixels `a b` become five output pixels in both directions:

```
a a (a|b) b b
```

The middle pixel is set when any source pixel next to it is. A line of one source pixel is then 3 output
pixels wide wherever it is; repeating pixels alternately 2 and 3 times would make lines uneven. Mixing
the colours for the middle pixel was tried as well and looks blurred.

Practical implementation:

- One row of tiles (8 source lines) becomes a band of 320 × 20 pixels in a DMA-capable internal buffer (12.8 KB).
- Bands that have not changed are not sent.
- A full 320×170 RGB565 frame is 108.8 KB; it can live in PSRAM, but the DMA transfer buffer must be internal RAM. Banded conversion is simpler and avoids PSRAM/cache issues.
- At 30 fps this is ~3.3 MB/s, comfortably below 80 MHz SPI (~10 MB/s), but the shared bus means the SD card and CC1101 also need time. Budget for 20–30 fps UI.

Colour:

- `ColorWhite` → light theme colour (e.g., #E8F0FF).
- `ColorBlack` → dark theme colour (e.g., #101418).
- `ColorXOR` is resolved by u8g2 into buffer bits before conversion; no special case.
- Icons are 1-bit masks; transparent pixels are simply background-coloured.
- The margins above and below are lit in the background colour, like on a monochrome LCD.
- A theme file can map the two colours and an accent; do not attempt per-app colour without a design pass.

Panel init:

- Use `esp_lcd_new_panel_st7789` or a custom init sequence matching the 1.9-inch 170×320 panel.
- Set `RGB` vs `BGR` order and inversion based on hardware **VERIFY**.
- Rotation 90° via MADCTL; offset 35 in the short direction (measured).
- Backlight on GPIO21 via LEDC, gamma-corrected.
- Panel sleep commands `0x10`/`0x11` for `furi_hal_display_set_power`.
- Use the software reset. GPIO40 is not the panel reset (measured), it belongs to the speaker.

### 7.4 Performance and tearing

- ST7789 has no vsync. Use a single logical frame and drop a commit if the previous transfer is still in flight.
- `canvas_commit()` is called by the GUI at its own cadence; a busy flag plus `esp_lcd_panel_io_register_event_callbacks` (`on_color_trans_done`) is enough.
- Do not block the GUI thread on SPI completion. If a commit is dropped, the next one will carry the full frame anyway (the canvas is retained).
- Measure with a logic analyzer: display flush latency, SD latency, and Sub-GHz register access latency on the shared bus.

## 8. Input backend

### 8.1 Physical reality

The board provides:

- Encoder A/B (GPIO4/5)
- Encoder push (GPIO0, also BOOT)
- Back/user button (GPIO6)

Momentum expects:

- Up, Down, Left, Right, OK, Back

### 8.2 Proposed mapping

| Physical action | Logical key | Notes |
| --- | --- | --- |
| Rotate clockwise | Down | List/menu navigation |
| Rotate counter-clockwise | Up | List/menu navigation |
| Encoder short press | OK | |
| Encoder long press | Long OK | Existing long-press semantics |
| Encoder repeat (held) | Repeat OK | Existing repeat semantics |
| Back short press | Back | |
| Back long press | Long Back | App-dependent |
| Back held + rotate CW | Right | For tabs, text cursor, horizontal widgets |
| Back held + rotate CCW | Left | |
| Optional: long Back toggles rotate axis | Up/Down ↔ Left/Right | With an on-screen indicator; useful for text input |

This preserves the most common interaction (rotate to move, press to select, Back to go back) and provides Left/Right through a modifier.

### 8.3 Implementation

Two viable approaches:

**A. Extend the input service with a board source (recommended).**

- Keep `input_pins[]` for OK and Back as GPIO buttons, using the existing debounce and press-timer logic. Point `input_pins` at GPIO0 and GPIO6.
- Add a board-specific encoder source that:
  - decodes quadrature in a 1 ms `FuriTimer` or the ESP32 PCNT peripheral;
  - accumulates detents;
  - tracks Back-held state for the modifier;
  - publishes synthetic `InputEvent`s through the same `FuriPubSub` used by the input service.
- Expose an internal `input_publish_event(InputKey key, InputType type)` in `input.c` so the encoder source can emit Press/Release/Short/Long/Repeat with sequence counters.

**B. Replace `input_pins` with a generic `FuriHalInput` backend.**

- Define a backend interface (`init`, `poll`/callback, `stop`) and implement STM32 GPIO and T-Embed encoder variants.
- Cleaner long-term, but a larger refactor of a core service.

Start with A; it is small and keeps the existing input behavior for the two real buttons.

### 8.4 Details

- Encoder quadrature: use the ESP32 PCNT unit or a GPIO ISR with a state table. Bruce uses the `RotaryEncoder` library with interrupts on both phases; PCNT is more robust and does not load the CPU.
- Detent mapping: one detent = one key press/release/short. Do not emit a key per electrical edge.
- Debounce: 1–5 ms; select guard ~200 ms after rotation (Bruce uses 200 ms) to avoid accidental OK while turning.
- GPIO0 is a strapping pin. Do not drive it low during reset; only read it after boot.
- Back+rotate combos must not emit Back. Hold Back for a few milliseconds before treating rotation as Left/Right; if rotation starts first, treat Back as a normal Back press.
- Text input is the hardest case. Document the modifier in the UI.
- Add a CLI/input test screen or log to verify every mapping before app testing.

## 9. Storage and bus management

### 9.1 Storage model

- `/ext` = microSD, FAT32, FatFS.
- `/int` = `/ext/.int` (current Momentum mapping), so no separate internal filesystem is needed.
- Settings, asset packs, dolphin state, and app data therefore require the SD card. Match upstream behavior: if SD is absent, skip optional initialization and show the appropriate UI.
- Do not introduce LittleFS for `/int` in v1; it diverges from Momentum's path semantics and migration code.

### 9.2 SD backend

- Use ESP-IDF's SDSPI host on the shared SPI bus: `sdspi_host_init`, `sdspi_host_init_device`, `esp_vfs_fat_register` or a raw block device.
- Momentum's `storage_ext.c` expects a `FuriHalSd` block API (`furi_hal_sd_init`, `read_blocks`, `write_blocks`, `info`, `is_present`). Implement those on top of `sdmmc_io_read_blocks`/`write_blocks` from the SDSPI device, or adapt `storage_ext.c` to IDF's `sdmmc_card_t`.
- Recommended: implement the `furi_hal_sd` block API, keeping `storage_ext.c`, `filesystem_api.c`, and all app-facing storage code unchanged.
- Mount retries and card removal/insertion: reuse the existing notification and retry logic.
- Card detect: the board has no documented CD pin. Treat mount failure as "no card"; optionally poll periodically or on user action.
- Timestamps: provide `f_getfattime` from the ESP32 RTC or SNTP; otherwise files show 1980.

### 9.3 SPI bus manager

One host, four devices:

| Device | CS | Clock | Mode | Notes |
| --- | --- | --- | --- | --- |
| LCD | 41 | 80 MHz | 0 | Write-only; DC pin 16 |
| SD | 13 | 4 MHz init, up to 25 MHz | 0 | Needs CS parking and retries |
| CC1101 | 12 | ~6–10 MHz | 0 | Register access short; do not hold across async TX/RX |
| nRF24 | 44 | ~4–8 MHz | 0 | Optional; shares CE with UART TX |

Implementation:

- Create one `spi_bus_config_t` on the shared pins.
- Create one `spi_device_interface_config_t` per device with its own clock, mode, CS, and queue size.
- A `FuriMutex` guards transactions; acquire at the `furi_hal_spi_acquire` level.
- Park all CS high at boot before any device init.
- Use `spi_device_polling_transmit` or interrupt transactions with a timeout. Never busy-wait indefinitely.
- Per-device clock changes are handled by IDF; do not reconfigure the whole bus per transfer.
- DMA: use `SPI_DMA_CH_AUTO` for display and SD; register access on CC1101 can be polling.
- Watch for MISO contention: if a device drives MISO while CS is high, the bus reads garbage.

### 9.4 I²C bus manager

One host, multiple devices:

| Device | Address | Notes |
| --- | --- | --- |
| BQ25896 | 0x6B | Power service |
| BQ27220 | 0x55 | Power service |
| PN532 | 0x24 | NFC |
| Grove/QWIIC | varies | External |

- A single mutex protects the bus.
- Power-service transactions are short; NFC transactions can be long. Do not hold the lock across a PN532 command that waits for a card.
- Use `i2c_master_probe` at init, then `i2c_master_transmit`/`receive`.
- Clock: 100 kHz for PN532 reliability initially; 400 kHz for PMIC/gauge if the bus supports it. Test with all devices populated.

## 10. Power, charger, and gauge

### 10.1 Initialization

1. Drive `PWR_EN` (GPIO15) high.
2. Start I²C (SDA 8 / SCL 18).
3. Probe BQ25896 at 0x6B and BQ27220 at 0x55.
4. **Do not call** `bq27220_init()` with Flipper's `furi_hal_power_gauge_data_memory` (2100 mAh profile). Either:
   - add a T-Embed profile with 1300 mAh and the vendor's CEDV values, or
   - add a no-config init path that reads the existing gauge configuration and only resets if `INITCOMP` is false.
5. Configure charge current ≤600 mA and the correct termination voltage. Verify with a meter.
6. Expose `furi_hal_power_get_pct`, `is_charging`, `is_charging_done`, voltage, current, temperature, design capacity, and health.

### 10.2 Sleep and shutdown

- `furi_hal_power_sleep()`: display off, backlight off, PN532 power-down, CC1101 sleep, CPU light sleep. Wake on encoder/back GPIO or USB.
- `furi_hal_power_off()`: PN532 power-down, CC1101 sleep, panel sleep, `PWR_EN` low, BQ25896 shutdown; fall back to deep sleep with ext0 wake on GPIO6.
- `furi_hal_power_reset()`: `esp_restart()`.
- `furi_hal_power_enable_external_3_3v()`: drives `PWR_EN`; note this also powers the CC1101 and LED ring, unlike Flipper's external 3.3 V rail.
- Insomnia: reference-count and block sleep.
- Suppress charge: BQ25896 charge-disable.
- OTG: BQ25896 boost; expose only after verifying the board's inductor/connector rating.
- No vibration motor: `furi_hal_vibro_on/off` become no-ops, or optionally pulse the LED ring.

### 10.3 Battery UI

- Flipper's power screen expects percentage, charging state, voltage, current, temperature, and health. Map all from the gauge.
- The 1300 mAh capacity changes runtime estimates; do not reuse Flipper's 2100 mAh assumptions in text or graphs.
- Charge limit and "charge complete" behavior come from the charger, not the gauge.

## 11. Sub-GHz

### 11.1 Reuse the stack, replace the device

Momentum already has the right seam:

- `lib/subghz/devices/types.h` defines `SubGhzDeviceInterconnect` (begin/end, reset/sleep/idle, load preset, set frequency, TX/RX, async TX/RX, RSSI/LQI, packet FIFO).
- `lib/subghz/devices/cc1101_int/` adapts the Flipper internal CC1101 to that interface.
- `lib/drivers/cc1101.c` is a portable register driver over `FuriHalSpiBusHandle`.
- `applications/drivers/subghz/cc1101_ext/` is a full external-CC1101 implementation and a useful state-machine reference (STM32 DMA/timer specific).

Implement a new backend, e.g. `ports/.../subghz_cc1101_esp32.c`:

- `begin`: acquire SPI, reset/verify CC1101, configure GDO pins.
- `load_preset`: write the existing `lib/subghz/devices/cc1101_configs.c` register sets.
- `set_frequency`: call `cc1101_set_frequency`, then select the antenna path via SW1/SW0 with a 10 ms settle. Cache the current band to avoid repeated switching.
- `set_tx`/`set_rx`: strobe TX/RX, configure GDO0 direction.
- `start_async_tx`: use an RMT TX channel on GDO0; feed durations/levels from the Sub-GHz encoder callback. The CC1101 stays in async serial TX mode; RMT generates the baseband waveform.
- `start_async_rx`: use an RMT RX channel on GDO0 (or GDO2) at ≥1 µs resolution; convert edges to level/duration callbacks.
- `is_async_complete_tx`, `stop_async_tx`, `stop_async_rx`: track RMT state.
- `get_rssi`/`get_lqi`: read CC1101 registers.
- Packet mode: `read_packet`/`write_packet` via the FIFO; `rx_pipe_not_empty`, CRC-valid.
- `check_tx`: apply `furi_hal_region` rules and frequency validity.

### 11.2 Antenna switch

- Apply on every frequency change, including hopping and scanning.
- Truth table: 315 → SW1=1/SW0=0; 434 → 1/1; 868/915 → 0/1.
- Settle 10 ms before TX. For scanning, consider switching only when the band changes.
- If a band is deaf, verify the switch truth table on hardware before changing the CC1101 configuration.

### 11.3 Timing and bus contention

- Async TX/RX uses GDO pins, not SPI, so display/SD traffic can continue between register accesses. Do not touch CC1101 registers during an active async operation.
- RMT resolution: 1 MHz (1 µs) is Bruce's choice; Momentum's shortest OOK pulses can be tens of microseconds, so 1 µs is likely adequate. Use 2 MHz if testing shows jitter.
- RMT channels are shared with IR and WS2812. Allocate at init and fail cleanly if unavailable.
- Compare captures against a Flipper Zero and a known remote; verify both OOK and 2-FSK presets.
- Regulatory: the region service must gate TX; do not add a "bypass region" path in the port.

## 12. NFC (PN532) — scope and limits

### 12.1 Why this is not a port

Flipper's `furi_hal_nfc` is a register-level ST25R3916 driver. It exposes:

- raw frame transmission/reception,
- bit-level timings and frame waiting,
- ISO14443A/B, ISO15693, FeliCa,
- poller and listener modes,
- collision and error events.

The PN532 is a high-level controller:

- It performs anticollision, CRC, and framing itself.
- Host commands are `InListPassiveTarget`, `InDataExchange`, `InCommunicateThru`, `TgInitAsTarget`, `TgGetData`, `TgSetData`.
- It supports ISO14443A/B and FeliCa; it does not support ISO15693.
- It does not expose the same raw timing control.

A `furi_hal_nfc` shim can cover a subset, but the existing Momentum NFC app (scenes, protocol support, emulation, attacks) assumes capabilities PN532 does not have.

### 12.2 Recommended scope

**v1:** no NFC. Hide the NFC app via target tags. Document the omission.

**v2:** a new "NFC (PN532)" feature:

- ISO14443A reader: Mifare Classic 1K/4K, Mifare Ultralight, NTAG213/215/216.
- Read UID, read/write blocks with key authentication.
- NDEF read/write for NTAG.
- Save/load in Momentum's `.nfc` file format where the data model fits.
- Basic emulation via `TgInitAsTarget` for NDEF/Mifare, with documented limits.
- No ISO15693, no FeliCa parity, no raw mfkey32 nonces, no arbitrary UID emulation unless PN532 proves capable.

**Alternative for full parity:** support an external ST25R3916 module over SPI (if a suitable module and antenna can be connected to the Grove/header). That is a hardware project, not a software port.

### 12.3 Integration details

- PN532 on shared I²C 0x24; reset 45; IRQ 17.
- Power-down before sleep; probe/reset sequence as Bruce does.
- Serialize I²C access with the power service.
- Do not block the GUI thread on NFC; use a worker thread/Furi event loop.
- Test with real cards and a logic analyzer; PN532 timing is less deterministic than the ST25R3916.

## 13. Infrared

- Keep `furi_hal_infrared`'s API: async RX start/stop, timeout, capture callback; async TX data callback, start/stop, signal-sent callback.
- TX: RMT TX channel with a 38 kHz carrier (configurable), duty ~1/3, on GPIO2. The callback provides alternating durations/levels; RMT encodes them.
- RX: RMT RX channel on GPIO1, capture edges with 1 µs resolution; convert to level/duration; use an `esp_timer` for the silence timeout.
- Reuse `lib/infrared` protocol decoders/encoders and `.ir` file format.
- Test with an `.irtest` corpus and a real remote; compare against Flipper captures.
- RMT channel budget: Sub-GHz async TX/RX, IR TX/RX, and WS2812 all want RMT. ESP32-S3 has multiple channels, but plan the allocation explicitly.

## 14. USB

- Replace `libusb_stm32` with TinyUSB.
- Refactor `FuriHalUsbInterface` so it does not expose `usbd_device*`; define a transport-neutral interface or a target-specific struct.
- Implement:
  - CDC single/dual: CLI, RPC, logs.
  - HID: BadUSB keyboard/mouse.
  - HID + U2F: security key; requires crypto and persistent key storage.
  - CCID: optional; verify demand.
- Composite configurations: Flipper switches between CDC, HID, U2F, CCID. TinyUSB supports composite descriptors; map the same user-facing modes.
- `furi_hal_usb_set_config`, lock/unlock, enable/disable, state callbacks.
- VBUS/charging detection via BQ25896, not a dedicated USB PHY signal.
- Test enumeration on Linux, Windows, macOS; test BadUSB against a target VM.

## 15. Audio, LEDs, vibration

### 15.1 Speaker

- `furi_hal_speaker_acquire/release/is_mine`, `start(frequency, volume)`, `set_volume`, `stop`.
- Implement a small I²S tone generator on BCLK 46 / LRCLK 40 / DIN 7:
  - sine or square table;
  - frequency range used by notifications and games;
  - digital volume;
  - no blocking in `start`.
- Or use the ESP-IDF I²S STD TX driver with a periodic DMA buffer filled from a tone generator task.
- GPIO40 does not conflict with the display (measured).

### 15.2 LEDs

- `furi_hal_light_set(LightRed/Green/Blue/Backlight, value)`, blink, sequence.
- Map RGB channels to the 8× WS2812 ring (GPIO14). Decide whether all LEDs show the same colour or the ring animates.
- Backlight is separate (GPIO21 PWM).
- Implement charging, notification, and boot sequences from Momentum's `furi_hal_light_sequence()` strings; keep the same sequence language.
- Current budget: 8 WS2812 at full white can draw significant current; cap brightness and avoid simultaneous full-white + charging.

### 15.3 Vibration

- No motor. `furi_hal_vibro_on/off` are no-ops.
- Optional: map vibration notifications to a brief LED pulse; document the substitution.

## 16. BLE and Wi-Fi

- Momentum's `bt` service and `furi_hal_bt` implement Flipper's BLE serial, HID, beacon, and key storage on the STM32WB coprocessor.
- The ESP32-S3 uses NimBLE on the same radio as Wi-Fi.
- Porting requires:
  - NimBLE GAP/GATT setup;
  - serial profile (NUS-like) for the BT CLI/RPC;
  - HID profile for Bad-KB/BLE keyboard;
  - beacon/advertising APIs;
  - bonding/key storage in NVS;
  - coexistence policy with Wi-Fi.
- This is a project of its own; defer until the core is stable.
- Wi-Fi is not part of Momentum core. It could later support OTA, asset downloads, or new apps; it competes with BLE and the nRF24 for 2.4 GHz.

## 17. Applications and manifests

### 17.1 Enabling apps

- Add `tembed` to `targets` for apps that work.
- Keep `targets=["f7"]` for hardware-bound apps until their backend exists.
- Generate the app table from the same manifests; do not maintain a separate hard-coded list.

### 17.2 Initial support matrix

| App / service | Verdict | Notes |
| --- | --- | --- |
| `gui`, `desktop`, `dialogs`, `notification` | Adapt | Display/input/power backends |
| `storage`, `archive` | Adapt | SD/FatFS; `/int` mapping |
| `loader` (internal apps) | Adapt | No FAP loading |
| `power`, `about`, `system_settings` | Adapt | BQ25896/BQ27220 |
| `momentum_app` | Adapt | Settings; RGB/backlight mapping |
| `dolphin`, `passport`, asset packs | Adapt | 1-bit assets; SD paths |
| `subghz` | Adapt | New CC1101 backend |
| `infrared` | Adapt | RMT backend |
| `bad_kb` | Adapt | TinyUSB HID |
| `u2f` | Adapt | TinyUSB + crypto |
| `gpio` | Adapt | ESP32 GPIO/Grove |
| `js_app` | Likely | mjs; audit hardware APIs |
| `nfc` | Subset/defer | PN532 limitations |
| `lfrfid`, `ibutton`, `onewire` | Unsupported | No hardware |
| `bt_settings`, `findmy`, `hid_ble` | Defer | NimBLE |
| `updater` | Replace | ESP-IDF OTA |
| External `.fap` catalogue | Defer | Xtensa ELF loader |

### 17.3 Menu and UX

- Hide unsupported apps from the main menu and settings rather than showing broken entries.
- Momentum's main-menu style settings (list, Wii, DSi, PS4, vertical, C64, compact, MNTM, cover flow) should work at 2.5×; test each with the encoder.
- Desktop keybind settings assume five keys. Map encoder/Back and expose only meaningful bindings.
- Add a "Controls" help screen explaining rotate, press, Back, and Back+rotate.
- Keep the status bar's battery/charging indicators accurate for 1300 mAh.

## 18. FAPs (external apps)

### 18.1 Why they do not work as-is

- `.fap` files are ELF32 ARM executables.
- `lib/flipper_application/elf/elf_file.c` implements ARM relocation types (`R_ARM_ABS32`, `R_ARM_THM_PC22`, `R_ARM_THM_JUMP24`, `R_ARM_THM_MOVT_ABS`, etc.).
- Xtensa uses `R_XTENSA_32`, `R_XTENSA_SLOT0_OP`, and other slot relocations, plus instruction/data cache coherency after loading.
- FAPs are compiled with the ARM toolchain and validated against `targets/f7/api_symbols.csv`.
- External apps are built against Flipper's SDK headers and HAL semantics.

### 18.2 Options

| Option | Work | Result |
| --- | --- | --- |
| Internal apps only (v1) | None | Core Momentum works; no external catalogue |
| Rebuild selected apps as internal | Per-app audit | A curated set of games/tools |
| Port the ELF loader to Xtensa | 3–4+ months | Full FAP support, API table regeneration, app build pipeline |
| Precompiled "app slots" | Medium | Limited, non-general alternative |

Recommendation: internal apps only for v1; revisit FAPs after the core and NFC/BLE decisions are settled.

## 19. Updater and OTA

- Flipper's updater app, DFU mode, and `flash_usb` flow are STM32-specific. Do not port them.
- Use ESP-IDF's OTA:
  - two OTA app slots;
  - `esp_ota_begin/write/end/set_boot_partition`;
  - rollback on failed boot (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`);
  - factory/recovery image optional.
- Provide:
  - `idf.py flash` for development;
  - a merged `.bin` for esptool/web flasher;
  - a documented recovery path (hold BOOT/encoder push + reset).
- Momentum's version screen should report the port's git commit and build date, not the Flipper DFU version.

## 20. Security and regulatory

- **RF:** enforce region rules and power limits; do not port "bypass region" features. The CC1101 antenna switch must be correct for the band. The device is not a calibrated instrument.
- **Battery:** respect the 600 mA charge limit, termination voltage, and temperature limits. Test charge/discharge and deep-sleep current.
- **USB:** BadUSB/U2F are legitimate features but can be misused; keep the same warnings as Momentum.
- **Secure boot/flash encryption:** optional. If enabled, plan key management and recovery; do not brick developer units.
- **Licensing:** Momentum is GPL-3.0. Bruce is AGPL-3.0; do not copy its code without a licensing review. LilyGo examples may be unlicensed; use them as hardware references, not source.

## 21. Phased execution plan

Progress is tracked in [`bringup.md`](../../../ports/t-embed-cc1101-plus/docs/bringup.md), decisions in [`decisions.md`](../../../ports/t-embed-cc1101-plus/docs/decisions.md).

The first version of this plan missed an existing port of the Flipper firmware to this board, [Sor3nt/Flipper-Zero-ESP32-Port](https://github.com/Sor3nt/Flipper-Zero-ESP32-Port). It proves that the approach works and that native external apps are possible (section 18). It has no top-level license, so it is a source of facts, not of code.

Durations assume one experienced engineer full time. Each phase has an exit gate; do not start the next phase until the gate passes.

### Phase 0 — Hardware validation and decisions (1–2 weeks)

**Tasks**

- Run the P0 checklist in [`hardware.md`](hardware.md): GPIO40, GPIO4, panel init, CC1101 switch, SD, PMIC/gauge, charge current, deep sleep.
- Build and flash Bruce to the board as a known-good reference; capture logic-analyzer traces of display init, SD mount, CC1101 TX/RX, and deep sleep.
- Decide: UI scale (2× vs 2.5×), input mapping, NFC scope, BLE scope, FAP scope, build option A/B.
- Confirm the exact Plus revision and schematic.

**Deliverables:** bring-up report with measurements and photos; decision record.

**Exit gate:** every P0 item is resolved or has a documented workaround.

### Phase 1 — ESP-IDF skeleton and Furi bring-up (3–4 weeks)

**Tasks**

- Create `ports/t-embed-cc1101-plus/` IDF project.
- Add `furi`, selected `lib`, services, and a minimal app set as components.
- Implement the Furi core patches: scheduler, critical sections, heap, log, RTC.
- Implement `app_main` boot flow and a "hello Furi" app that exercises threads, queues, timers, event loop, records, pub/sub, and `FuriString`.
- Route logs to USB CDC/UART.
- Set up CI build and artifact.

**Exit gate:** the board boots, logs, creates threads, and runs a Furi smoke test for 1 hour without a watchdog reset.

### Phase 2 — Board HAL: display, input, power, storage (4–6 weeks)

**Tasks**

- SPI bus manager and CS parking.
- ST7789 display backend and 1bpp→RGB565 conversion.
- Encoder input backend and key mapping.
- SD/FatFS backend; `/ext` and `/int` paths.
- PMIC/gauge; battery UI; charge current; no Flipper gauge profile.
- Backlight and LED ring basics.
- `canvas_init`/`canvas_commit` refactor.

**Status:** done 2026-12-29, see `ports/t-embed-cc1101-plus/docs/bringup.md`.

**Exit gate:** the desktop renders, menus navigate with the encoder, SD files browse, battery shows correct values, and the display sleeps/wakes.

### Phase 3 — Services and core apps (3–5 weeks)

**Tasks**

- Enable `storage`, `gui`, `dialogs`, `notification`, `loader`, `desktop`, `archive`, `settings`, `about`, `momentum_app`, `dolphin`.
- Generate the app table from manifests.
- Asset generation and asset packs.
- Settings persistence and migration paths.
- Hide unsupported apps.

**Status:** done 2026-12-29, except the 24-hour soak.

**Exit gate:** a usable Momentum desktop with menus, archive, settings, and asset packs; 24-hour soak with app launches.

### Phase 4 — Sub-GHz (4–6 weeks)

**Tasks**

- Implement the `SubGhzDeviceInterconnect` backend.
- RMT async TX/RX; antenna switch; presets; region rules.
- Enable the Sub-GHz app and its CLI.
- Compare RX/TX with Flipper and known remotes; test hopping and scanning.

**Status:** implemented 2026-12-29. A car key was captured raw, replayed, and the car reacted (2026-12-29). The antenna switch was not characterised separately, see `ports/t-embed-cc1101-plus/docs/bringup.md`.

**Exit gate:** 315/433/868/915 MHz receive and transmit work; captures match; no bus deadlocks.

### Phase 5 — IR and USB (3–4 weeks)

**Tasks**

- RMT IR TX/RX; port `furi_hal_infrared`; enable the IR app.
- TinyUSB CDC and HID; enable BadUSB; U2F if feasible.
- CLI and RPC over CDC.

**Status:** implemented 2026-12-29, without TinyUSB and U2F. Infrared replayed a Samsung TV remote. Windows is open, see `ports/t-embed-cc1101-plus/docs/bringup.md`.

**Exit gate:** record/replay a known remote; BadUSB types a script; CLI/RPC work on Linux and Windows.

### Phase 6 — NFC subset (8–12 weeks)

**Tasks**

- PN532 host driver and I²C arbitration.
- ISO14443A reader for Mifare Classic/Ultralight/NTAG.
- `.nfc` file integration; basic emulation.
- Feature-gate unsupported scenes; document limits.
- Test with real cards.

**Status:** implemented 2026-12-29. Writing to cards is open, see `ports/t-embed-cc1101-plus/docs/bringup.md`.

**Exit gate:** read/write/emulate the documented subset; no I²C lockups; power service remains responsive.

### Phase 7 — Power, audio, and polish (2–3 weeks)

**Tasks**

- Sleep/wake/shutdown; deep-sleep current.
- I²S speaker tones; notification sequences.
- LED ring sequences; brightness.
- Battery calibration; charge/discharge tests.
- UI polish: margins, theme, controls help.

**Exit gate:** a week of daily use without battery, audio, or display regressions.

### Phase 8 — BLE (8–12 weeks, optional)

**Tasks**

- NimBLE GAP/GATT; serial, HID, beacon; bonding/NVS.
- Coexistence with Wi-Fi; power impact.
- Enable `bt_settings`, `hid_ble`, `findmy` if applicable.

**Exit gate:** BLE serial and HID work with common hosts; no 2.4 GHz instability.

### Phase 9 — FAPs (10–16 weeks, optional)

**Tasks**

- Xtensa ELF loader; relocation types; cache coherency.
- API symbol table generation; app build pipeline.
- Memory limits and PSRAM execution policy.
- Audit the external catalogue.

**Exit gate:** a small set of FAPs runs from SD with correct symbol resolution and no crashes.

### Phase 10 — Stabilization and release (4–8 weeks, ongoing)

**Tasks**

- Regression matrix, long soak, power/thermal, RF compliance.
- Documentation, flashing instructions, recovery.
- CI releases and versioning.
- Upstream sync process.

**Exit gate:** a release candidate meets the core definition of done.

### Timeline summary

| Milestone | Phases | Calendar (1 engineer) |
| --- | --- | --- |
| Boots to GUI | 0–2 | 2–3 months |
| Usable core | 0–5, 7 partial | 4–6 months |
| Core + NFC subset | 0–7 | 6–9 months |
| Core + NFC + BLE | 0–8 | 9–12 months |
| FAPs | +9 | +3–4 months |

## 22. Testing and validation

### 22.1 Unit and component tests

- Furi: threads, mutexes, queues, event loop, timers, pub/sub, records, strings, heap accounting.
- Storage: mount/remount, long paths, Unicode, full card, removal during write.
- Sub-GHz: preset register sets, frequency calculation, region gating, raw encode/decode round trips.
- IR: protocol encode/decode round trips using `.irtest` assets.
- Input: quadrature decode, detents, long/repeat, Back+rotate combos.
- Display: buffer conversion golden images (1bpp → RGB565).
- Power: gauge/charger mock tests; charge state transitions.

Momentum's on-device `unit_tests` app can be adapted for the port; pure libraries can also get host tests with a small harness.

### 22.2 Hardware-in-the-loop

- Logic analyzer on SPI (all CS lines), I²C, GDO0/GDO2, IR, I²S.
- RF: a second receiver (Flipper or a bench receiver) for Sub-GHz; a spectrum analyzer for harmonics and power.
- Power meter: boot, idle, display on/off, radio TX, deep sleep.
- Thermal camera or thermocouple during charging and continuous TX.
- USB protocol analyzer for CDC/HID enumeration.

### 22.3 Comparison testing

- Record the same OOK and 2-FSK signals on Flipper and the T-Embed; compare edge timings.
- Replay the same `.sub` files on both.
- Compare IR captures and `.ir` files.
- Compare battery percentage against a bench supply/current measurement.

### 22.4 UI and app sweep

- Every built-in app: open, navigate every scene, back out, relaunch.
- Text input, byte input, menus, dialogs, popups, file browser.
- All main-menu styles and desktop animations.
- Asset packs: switch, reboot, verify animations/icons/fonts.
- Encoder mapping in lists, tabs, and text fields.

### 22.5 Stress and soak

- 24-hour loop: launch apps, browse SD, transmit Sub-GHz, play sounds, sleep/wake.
- SD hot-plug and removal during write.
- Low battery and charging transitions.
- Brownout and reset during OTA.
- Memory fragmentation over days.

### 22.6 CI

- ESP-IDF build for the port on every change.
- Size report (app, RAM, PSRAM).
- Host tests for pure libraries.
- Artifact: merged `.bin`, partition table, flashing script.
- Optional hardware runner for smoke tests.

## 23. Risks and mitigations

| Risk | Probability | Impact | Mitigation |
| --- | --- | --- | --- |
| PN532 cannot match the NFC app's assumptions | High | High | Scope NFC to ISO14443A subset; hide unsupported features; consider external ST25R3916 |
| Furi/ESP-IDF scheduler integration causes subtle breakage | Medium | High | Patch narrowly; smoke-test threads/queues/timers early; keep a scheduler design note |
| Shared SPI bus causes SD/display/radio corruption | High | High | Bus manager, CS parking, mutex, logic-analyzer tests, conservative clocks |
| Encoder UX cannot express Left/Right comfortably | High | Medium | Modifier mapping, axis toggle, controls help; user testing |
| GPIO40 LCD reset / LRCLK conflict | Ruled out | None | Measured: the panel ignores GPIO40 |
| Gauge/charger profile mismatch damages battery or reports wrong charge | Medium | High | Do not write Flipper profile; measure charge current; use vendor values |
| FAP loader effort balloons | High | Medium | Internal apps first; defer FAPs |
| BLE rewrite slips | High | Medium | Defer; treat as separate milestone |
| Display conversion too slow or tears | Medium | Medium | Banded DMA, dropped frames, 2× scale, measure |
| RMT channel exhaustion | Medium | Medium | Explicit allocation plan; share only where safe |
| Regulatory non-compliance | Medium | High | Region gating, power limits, antenna match, legal review |
| Upstream merge conflicts | Medium | Medium | Isolate port; minimal core patches; CI against upstream |
| Board revision differences (Plus vs base) | Medium | Medium | Verify schematic; keep board constants in one header |
| License contamination from Bruce/AGPL | Low | High | Reimplement; no copied code; review before distribution |

## 24. Decisions needed

1. **Product identity:** name and version of the port (e.g., "Momentum for T-Embed"), and whether it is an official downstream target.
2. **Build path:** pure IDF (A) then fbt wrapper (B), or invest in native fbt (C).
3. **UI scale:** decided, 2.5× (see 7.3). Open: theme colours.
4. **Input mapping:** Back+rotate vs axis toggle; how to expose Left/Right in text input.
5. **NFC scope:** none, PN532 subset, or external ST25R3916.
6. **BLE scope:** defer, or include NimBLE in the first release.
7. **FAP scope:** internal-only forever, curated internalization, or Xtensa loader.
8. **SD requirement:** match upstream (`/int` on SD) or add a small NVS/LittleFS fallback for settings.
9. **Gauge profile:** vendor-provided 1300 mAh profile vs no-config read-only path.
10. **Upstream strategy:** keep the port in a fork/branch, or propose the HAL seam and target as upstream changes.

## 25. First sprint backlog (2 weeks)

1. **Hardware validation**
   - Confirm GPIO40, GPIO4, panel init, CC1101 switch, SD, PMIC/gauge, charge current, deep sleep.
   - Photograph and record logic-analyzer traces; write `docs/bringup.md`.
2. **IDF skeleton**
   - `ports/t-embed-cc1101-plus/` builds and flashes a hello-world.
   - Display init + encoder demo + backlight PWM.
3. **Furi smoke test**
   - Patch scheduler; boot a Furi thread; log over USB CDC.
4. **Bus manager prototype**
   - One SPI host; LCD + SD devices; CS parking; mount a card.
5. **Decision record**
   - UI scale, input mapping, build path, NFC/BLE/FAP scope.

## 26. Appendix A — App enablement checklist

For each app added to the port:

- [ ] Manifest has `targets=["f7", "tembed"]` (or only `tembed` if Flipper is not desired).
- [ ] Sources compile for Xtensa with `-Werror`.
- [ ] No direct STM32 LL/HAL includes.
- [ ] No direct `usbd_device` usage.
- [ ] No assumption of two SPI buses or a dedicated power I²C bus.
- [ ] UI works at 128×64 logical resolution.
- [ ] All input actions reachable with encoder + Back (+ modifier).
- [ ] Storage paths use `/int`/`/ext` and work with the SD-only model.
- [ ] Long-running operations yield to the GUI and do not hold bus locks.
- [ ] Tested with SD removal, low battery, and sleep/wake.

## 27. Appendix B — HAL bring-up order

1. GPIO + delay + logging.
2. SPI bus manager (LCD, SD).
3. Display backend.
4. Encoder + buttons.
5. I²C + PMIC/gauge.
6. SD/FatFS.
7. Furi services and desktop.
8. CC1101.
9. IR.
10. USB CDC/HID.
11. Audio/LED.
12. PN532.
13. BLE.
14. FAP loader.

This order is deliberate: each step unlocks the next, and the GUI becomes a test harness early.

## 28. Appendix C — What "done" means per subsystem

| Subsystem | Done when |
| --- | --- |
| Furi | Threads, queues, event loop, timers, records, heap, logs stable for 1 hour |
| Display | Desktop and all module screens render at 2.5× with correct colours and no tearing during normal use |
| Input | Every key is reachable; encoder detents map one-to-one; no accidental OK while rotating |
| Storage | Mount, browse, read/write, remove/reinsert, and survive full card |
| Power | Correct percentage/charging; charge ≤600 mA; sleep/wake; deep-sleep current measured |
| Sub-GHz | RX/TX at all bands; captures match Flipper; antenna switch correct; region gating |
| IR | Record/replay known remotes; `.irtest` passes |
| USB | CDC CLI/RPC and HID BadUSB enumerate on Linux/Windows |
| NFC | Documented ISO14443A subset works; unsupported features are hidden |
| Audio | Notification tones audible and non-blocking; volume control |
| LEDs | Boot, charging, and notification sequences; brightness cap |
| Apps | Support matrix complete; unsupported apps hidden; app sweep passes |
| Release | CI artifacts, flashing/recovery docs, license review, regulatory notes |
