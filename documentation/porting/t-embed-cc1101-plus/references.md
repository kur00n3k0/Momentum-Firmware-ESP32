# References and retrieval notes

All URLs were accessed on 2026-12-29. Repository commit IDs are recorded so the analysis can be reproduced.

## 1. LilyGo T-Embed CC1101 Plus

| Source | URL | What it was used for |
| --- | --- | --- |
| Product page | https://lilygo.cc/products/t-embed-cc1101-plus | Identity, price, variants, box contents, headline specs. **Returned HTTP 429 during research.** |
| Product page (regional) | https://lilygo.cc/en-us/products/t-embed-cc1101-plus | Same content; also rate-limited |
| LilyGo wiki — T-Embed CC1101 | https://wiki.lilygo.cc/products/t-embed-series/t-embed-cc1101/ | Confirmed specs, pin map, GPIO40 conflict, no touch, no nRF24 on base |
| Official hardware repo | https://github.com/Xinyuan-LilyGO/T-Embed-CC1101 | README, pin map, schematic, examples, 3D files |
| Repo revision | commit `702c292`, 2026-11-27 | Pinned reference |
| Pin map document | `docs/pinmap_cn.md` in the repo | Detailed pin table and conflict notes |
| Schematic | `hardware/T-Embed-CC1101 V1.0 24-07-29.pdf` | Net names: `LCD_RES → IO40`, `SPK LRCLK → IO40`, `RF_RST → IO45`, I²C 8/18, SPI 11/9/10 |
| Base README | `README.md` in the repo | Specs, pin definitions, antenna switch table, nRF24 extension module, SD FAQ |
| Examples | `examples/` in the repo | Display, encoder, CC1101, PN532, IR, audio, battery, nRF24, deep sleep, factory |
| 3D files | `3D_files/` in the repo | Mechanical reference |
| OpenELAB guide | https://openelab.com/blogs/learn/lilygo-t-embed-cc1101-plus-guide | Plus = base + nRF24, antenna variants, cautions |
| OpenELAB engineering wiki | https://wiki.openelab.io/aiot/lilygo/lilygo-t-embed-cc1101-plus-development-guide | Pin map, nRF24 CS44/CE43 no IRQ, 1300 mAh, 600 mA charge limit, GPIO40 caveat |
| Probots listing | https://probots.co.in/lilygo-t-embed-cc1101-plus-esp32-s3-development-board.html | Dimensions and retailer specs (page returned 403 to automated fetch; used via search extraction) |
| Manuals.plus listing | https://manuals.plus/asin/B0FMFD54K3.pdf | Manual search result; PDF endpoint returned an HTML block page |

### Existing Flipper firmware port

| Source | URL | What it was used for |
| --- | --- | --- |
| Sor3nt/Flipper-Zero-ESP32-Port | https://github.com/Sor3nt/Flipper-Zero-ESP32-Port | Linked from the LilyGo README. Commit `e6ec119`, archived 2026-11-23. Pin map cross-check, feasibility. It assigns GPIO40 to both the LCD reset and the speaker word clock. No top-level license; no code used. Its README warns about a third-party build with malware |

### Product-page data caveat

The live product page was rate-limited (HTTP 429). The following values come from the search-engine extraction of that page and are consistent with the official wiki/repo, but should be re-checked before publication:

- Price: US$63.02
- Rating: 4.07/5 from 87 reviews
- SKUs: K268 (internal antenna), K268-01 (external antenna, 3 antennas included)
- Box: board, NFC tag, 4 screws
- "Plus = T-Embed CC1101 with an added nRF24L01 module"
- Battery voltage detection on IO4 (conflicts with encoder A; **VERIFY**)

## 2. Bruce firmware

| Source | URL / revision | What it was used for |
| --- | --- | --- |
| Repository | https://github.com/BruceDevices/firmware | Reference firmware |
| Revision | commit `2b6ba4d`, 2026-11-12, Bruce 1.17 | Pinned reference |
| Board env | `boards/lilygo-t-embed-cc1101/lilygo-t-embed-cc1101.ini` | Authoritative pins and feature flags |
| Shared env | `boards/lilygo-t-embed-cc1101/lilygo-t-embed.ini` | Non-CC1101 variant |
| Board implementation | `boards/lilygo-t-embed-cc1101/interface.cpp` | `_setup_gpio` (line 59), `_post_setup_gpio` (196), `InputHandler` (211), `powerOff` (213), `powerDownNFC` (219), `powerDownCC1101` (240), `checkReboot` (251), `isCharging` (394) |
| Main loop / input task | `src/main.cpp` | Input task around 84–110; display dimensions around 156–163 |
| Display | `src/core/display.cpp` | Panel sleep/wake, brightness helpers |
| Power save | `src/core/powerSave.cpp` | `checkPowerSaveTime` (16), `sleepModeOn` (32) |
| Storage | `src/core/sd_functions.cpp` | `setupSdCard` (51), shared-SPI mounting |
| Bus HAL | `src/core/bus_HAL.cpp`, `bus_HAL.h` | SPI bus acquisition, I²C leases |
| Encoder | `src/hal/inputs/encoder.cpp` | Quadrature decode, navigation flags |
| Backlight | `src/hal/bright/bright.cpp` | LEDC PWM |
| PMIC / gauge | `src/hal/power/pmic.cpp`, `gauge.cpp` | BQ25896/BQ27220 |
| CC1101 | `src/modules/rf/rf_utils.cpp` | `initRfModule` (237), `initCC1101once` (372), `setMHZ` (391), `setup_rf_rx` (551) |
| CC1101 TX | `src/modules/rf/rf_send.cpp`, `emit.cpp`, `rf_jammer.cpp` | GDO0 toggling |
| PN532 | `src/modules/rfid/`, `lib/Adafruit-PN532/` | High-level NFC |
| IR | `src/modules/ir/` | IRremoteESP8266 |
| Audio | `src/modules/others/audio*` | I²S/PDM |
| LEDs | `src/core/led_control.cpp` | FastLED WS2812 |
| nRF24 | `src/modules/NRF24/` | RF24 library |
| Build config | `platformio.ini` | Platform, Arduino core, libraries, flags |
| License | `LICENSE` | AGPL-3.0 |

**License note:** Bruce is AGPL-3.0. Momentum is GPL-3.0. This analysis uses Bruce only as a behavioural and hardware reference. Do not copy Bruce source into Momentum without a licensing review.

## 3. Momentum Firmware files referenced

| Path | Why it matters |
| --- | --- |
| `documentation/fbt.md` | Build system and targets |
| `documentation/AppManifests.md` | App manifest schema |
| `documentation/AppsOnSDCard.md` | FAP model and API versioning |
| `documentation/HardwareTargets.md` | Target definitions |
| `documentation/UnitTests.md` | On-device unit tests |
| `furi/furi.c` | `furi_init`/`furi_run` scheduler assumptions (lines 8–22) |
| `furi/flipper.c` | Boot sequence, service startup, asset packs |
| `targets/f7/src/main.c` | Flipper `main()` and boot-mode/recovery flow |
| `furi/core/thread.c` | `xTaskCreateStatic` (line 406), scheduler checks (165) |
| `furi/core/critical.c` | `__disable_irq()` (line 18) |
| `furi/core/check.c` | STM32 include (line 4), `__disable_irq()` (138, 191) |
| `furi/core/memmgr_heap.c` | STM32 linker symbols and heap implementation (43–44) |
| `applications/services/gui/canvas.c` | u8g2 setup (31–34), `canvas_commit`/`u8g2_SendBuffer` (73–75) |
| `lib/u8g2/u8g2_glue.c` | `u8g2_Setup_st756x_flipper`, 128×64 buffer |
| `applications/services/gui/canvas.h` | Canvas API and font/colour types |
| `applications/services/input/input.c` | GPIO input service, debounce, press timer |
| `targets/f7/furi_hal/furi_hal_resources.c` | `input_pins[]`, GPIO resources |
| `applications/services/storage/storage_processing.c` | `/int` → `/ext/.int` mapping (around 607) |
| `applications/services/storage/storages/storage_ext.c` | FatFS/SD mount and block API |
| `targets/furi_hal_include/furi_hal_sd.h` | SD block API |
| `targets/f7/furi_hal/furi_hal_power.c` | BQ25896/BQ27220 init (60–120), power APIs |
| `targets/f7/furi_hal/furi_hal_power_config.c` | Flipper 2100 mAh gauge profile |
| `lib/drivers/bq27220.c` | Gauge init writes data memory (271+) |
| `lib/drivers/bq25896.c` | Charger driver |
| `targets/f7/furi_hal/furi_hal_spi_config.h` | Two-bus model (R and D) |
| `targets/f7/furi_hal/furi_hal_i2c_config.h` | Power and external I²C buses |
| `lib/drivers/cc1101.c` | Portable CC1101 register layer |
| `lib/subghz/devices/types.h` | `SubGhzDeviceInterconnect` |
| `lib/subghz/devices/cc1101_int/` | Internal CC1101 adapter |
| `applications/drivers/subghz/cc1101_ext/` | Full external CC1101 implementation |
| `targets/furi_hal_include/furi_hal_infrared.h` | IR HAL API |
| `targets/furi_hal_include/furi_hal_light.h` | Light API (`LightRed/Green/Blue/Backlight`) |
| `targets/furi_hal_include/furi_hal_speaker.h` | Speaker API |
| `targets/furi_hal_include/furi_hal_usb.h` | `FuriHalUsbInterface`, CDC/HID/U2F/CCID |
| `lib/flipper_application/elf/elf_file.c` | ARM relocation handling (`R_ARM_*`) |
| `targets/f7/application_ext.ld` | FAP linker script (ARM) |
| `targets/f7/api_symbols.csv` | FAP API symbol table (4,677 lines) |
| `fbt_options.py` | Build config, app sets, targets |
| `scripts/fbt/appmanifest.py` | Manifest parser usable outside SCons |
| `scripts/fbt_tools/fbt_apps.py` | `applications.c` generator |
| `scripts/assets.py` | Icon/asset compiler |
| `scripts/asset_packer.py` | Asset pack compiler |
| `assets/ReadMe.md` | Asset naming rules |

## 4. Measurement and analysis commands used

These are the local analyses that produced the quantitative statements in this document:

```bash
# HAL size
wc -l targets/f7/furi_hal/*.c
# -> 18,560 lines across 52 files

# Distinct furi_hal identifiers referenced by firmware code
grep -rho 'furi_hal_[a-zA-Z0-9_]*' applications lib furi | sort -u | wc -l
# -> about 506

# FAP API surface
wc -l targets/f7/api_symbols.csv
# -> 4,677 lines

# App target restrictions
grep -rl 'targets=' --include=application.fam applications | wc -l
# -> 40 manifests

# External app catalogue
ls applications/external | wc -l
# -> 245 entries

# Display buffer
sed -n '272,282p' lib/u8g2/u8g2_glue.c
# -> u8g2_m_16_8_f: 16 x 8 tiles = 128 x 64

# /int mapping
sed -n '600,615p' applications/services/storage/storage_processing.c
# -> /int -> /ext/.int
```

## 5. Confidence levels

| Claim | Confidence | Basis |
| --- | --- | --- |
| Pin map for LCD, SD, CC1101, nRF24, PN532, encoder, IR, audio, LEDs, power | High | LilyGo README, pin map document, schematic, Bruce board file agree |
| CC1101 antenna switch truth table | High | LilyGo README and Bruce `setMHZ()` agree |
| Plus adds nRF24L01 | High | LilyGo product page extraction, OpenELAB, Bruce comments |
| BQ25896/BQ27220 at 0x6B/0x55 | High | LilyGo README/pin map, Bruce board file |
| 1300 mAh, 600 mA charge limit | High | LilyGo wiki/OpenELAB/Bruce constant |
| GPIO40 = speaker LRCLK only, not LCD reset | High | Measured on the board, contradicts the schematic net name and the LilyGo wiki warning |
| GPIO4 = encoder A only, no battery sense | High | Measured on the board, contradicts the product page |
| 170×320 panel, ST7789V | High | LilyGo wiki/README and multiple sources |
| No touch, no LF RFID, no iButton, no LoRa | High | LilyGo wiki/OpenELAB/README |
| PN532 lacks ISO15693 | High | PN532 datasheet/spec |
| FAP loader is ARM-specific | High | Source inspection of `elf_file.c` |
| `/int` maps to `/ext/.int` | High | Source inspection of `storage_processing.c` |
| Exact effort estimates | Low | Planning judgement; depends on team and scope |

## 6. Reproduction

To reproduce the hardware reference locally:

```bash
git clone --depth 1 https://github.com/Xinyuan-LilyGO/T-Embed-CC1101.git
git clone --depth 1 https://github.com/BruceDevices/firmware.git
```

Pinned revisions:

- LilyGo: `702c292fe0cacee9d7938befa270f9813f1ef38b`
- Bruce: `2b6ba4d490bfcf94ce2574c6154537dbd5838c3d`

The Momentum tree used for this analysis is the working copy at `the root of this repository` (no git metadata in this snapshot). Re-check line numbers against the current upstream before relying on them.
