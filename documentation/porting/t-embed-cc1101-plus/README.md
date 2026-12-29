# Porting Momentum Firmware to the LilyGo T-Embed CC1101 Plus

**Status:** phases 0 to 6 of the plan are implemented, with the gaps listed in [`bringup.md`](../../../ports/t-embed-cc1101-plus/docs/bringup.md), in [`ports/t-embed-cc1101-plus`](../../../ports/t-embed-cc1101-plus/README.md).
**Date:** 2026-12-29
**Target:** LilyGo T-Embed CC1101 Plus (SKU K268 internal antenna / K268-01 external antenna)
**Reference firmware:** Bruce 1.17 (`BruceDevices/firmware`, commit `2b6ba4d`, 2026-11-12)
**Reference hardware tree:** `Xinyuan-LilyGO/T-Embed-CC1101` (commit `702c292`, 2026-11-27)

This folder answers three questions:

1. What exactly is the T-Embed CC1101 Plus, electrically and mechanically?
2. How does an existing firmware (Bruce) bring this board up and drive every peripheral?
3. How should Momentum be ported, in what order, and with what risks and limits?

## Documents

| File | Contents |
| --- | --- |
| [`hardware.md`](hardware.md) | Product data, full pin map, bus topology, power tree, radio/antenna details, hardware verification checklist, comparison with Flipper Zero |
| [`bruce-case-study.md`](bruce-case-study.md) | How Bruce initializes and runs this exact board: display, input, power, storage, CC1101, PN532, IR, audio, LEDs, USB, deep sleep |
| [`port-plan.md`](port-plan.md) | Target architecture, build integration, HAL mapping, display/input/storage/power/radio design, phased plan, testing, risks, decisions |
| [`references.md`](references.md) | Source links, commit IDs, file references, retrieval caveats |

## Executive verdict

**A core Momentum port is feasible. Full Flipper Zero feature parity is not.**

The T-Embed CC1101 Plus is unusually well matched to Momentum for a non-Flipper board:

- It uses the **same CC1101 Sub-GHz transceiver** as the Flipper Zero.
- It uses the **same BQ25896 charger and BQ27220 fuel gauge** as the Flipper Zero.
- It has a microSD slot, IR TX/RX, USB-C OTG, a speaker, an RGB LED ring, Wi-Fi/BLE, and 8 MB PSRAM.
- Its ESP32-S3 has substantially more flash (16 MB) and PSRAM (8 MB) than the Flipper's STM32WB55.

It is still a different machine in the places that matter:

| Area | Flipper Zero | T-Embed CC1101 Plus | Port consequence |
| --- | --- | --- | --- |
| MCU | STM32WB55RG, Cortex-M4F, 1 MB flash / 256 KB RAM | ESP32-S3, dual-core LX7, 16 MB flash / 8 MB PSRAM | New toolchain, new HAL, new boot flow |
| Display | 128×64 1-bit monochrome LCD | 170×320 ST7789V colour IPS | Keep the 128×64 logical canvas, upscale and colourise |
| Input | 5-way D-pad + Back | Rotary encoder + encoder push + Back | Encoder decode and a Left/Right modifier are required |
| Sub-GHz | CC1101 | CC1101 + antenna band switch | Same protocol stack, new device backend |
| NFC | ST25R3916, ISO14443A/B, ISO15693, FeliCa | PN532, 13.56 MHz, ISO14443A/B + FeliCa, no ISO15693 | NFC is a subset, not a port |
| LF RFID | 125 kHz analogue front end | none | Unsupported |
| iButton | 1-Wire | none (Grove/header GPIO possible) | Unsupported without an external adapter |
| Feedback | Vibration motor, piezo speaker, RGB LED, backlight | No motor, I2S speaker, 8× WS2812, backlight | Map vibration to LED/no-op; new audio backend |
| BLE | STM32WB radio stack | ESP32-S3 Wi-Fi/BLE 5 | NimBLE rewrite; defer |
| Apps | ARM `.fap` ELF loader with symbol API | Xtensa LX7, different ELF relocations | FAPs are not portable as-is; internal apps first |
| Update | DFU / qFlipper / updater app | ESP-IDF bootloader, OTA, esptool | Replace, do not port, the updater |

### Recommendation

Build a **"Momentum core" port** in stages:

1. ESP-IDF project, Furi on ESP-IDF FreeRTOS.
2. Board bring-up: display, encoder input, PMIC/gauge, SD.
3. Services and internal apps, with the existing 128×64 UI rendered to the colour panel.
4. Sub-GHz on the onboard CC1101.
5. IR and USB HID.
6. NFC subset using PN532 (later).
7. BLE and FAPs only after the core is stable.

Do **not** attempt a big-bang port that includes NFC parity, BLE, and the FAP loader in the first milestone. Those three are each larger than the rest of the core port.

### Rough effort

Assumes one experienced embedded engineer, familiar with both ESP-IDF and Momentum, working full time; excludes upstream review and hardware certification.

| Scope | Estimate |
| --- | --- |
| Bring-up through a booting GUI on hardware | 6–10 weeks |
| Usable core: GUI, storage, power, settings, archive, Sub-GHz, IR, BadUSB | 4–6 months |
| Core plus PN532 NFC subset and polish | 6–9 months |
| Add BLE (NimBLE) | +2–3 months |
| Add Xtensa FAP loader | +3–4 months |
| Broad app parity and long-term maintenance | 12+ months |

These are planning numbers, not commitments. The biggest schedule risks are PN532 semantics, the Furi/ESP-IDF scheduler mismatch, and the shared SPI bus.

## Key findings up front

1. **The T-Embed Plus is the base T-Embed CC1101 plus an onboard nRF24L01.** The nRF24 is a separate 2.4 GHz radio (CS GPIO44, CE GPIO43, IRQ not connected), not a CC1101 mode. Everything else is the same board family.
2. **All SPI peripherals share one bus** (SCK 11 / MOSI 9 / MISO 10): LCD, microSD, CC1101, nRF24. Momentum's Flipper target assumes separate display and radio buses. The port needs a real SPI bus manager and CS parking.
3. **The PMIC and gauge are the same chips as Flipper**, but the battery is 1300 mAh, not 2100 mAh. Momentum's current gauge initialization writes a 2100 mAh Flipper profile. That must not be reused blindly on this board.
4. **`/int` is not a separate flash filesystem in current Momentum.** `storage_processing.c` maps `/int` to `/ext/.int` on the SD card. The port therefore needs SD/FatFS, not a new internal flash filesystem. This significantly reduces storage work.
5. **Furi assumes it owns the scheduler.** `furi_init()` and `furi_run()` assert that the FreeRTOS scheduler has not started, and `furi_run()` calls `vTaskStartScheduler()`. Under ESP-IDF, `app_main()` runs after the scheduler is already running. A small, well-isolated Furi core patch is required.
6. **The display is not a hardware problem; it is a scaling problem.** Momentum renders into a 128×64 1-bit u8g2 buffer (`u8g2_m_16_8_f`) and flushes it in `canvas_commit()`. Replace the flush with an ST7789 backend that upscales the same buffer. Apps need no changes.
7. **The Sub-GHz port has a clean seam.** `lib/subghz/devices/types.h` defines `SubGhzDeviceInterconnect`; `lib/drivers/cc1101.c` is a portable register driver over `FuriHalSpiBusHandle`. Implement one new backend and keep the entire protocol stack and app.
8. **FAPs cannot run as-is.** `lib/flipper_application/elf/elf_file.c` handles ARM relocation types (`R_ARM_*`) and FAPs are built with the ARM toolchain. Xtensa requires different relocations, cache handling, and an API symbol table. Build apps into the firmware for v1.

## Source caveat

The LilyGo product page (`lilygo.cc/products/t-embed-cc1101-plus`) returned HTTP 429 during this research. Its specifications below are taken from the search-engine extraction of that page and cross-checked against the official LilyGo wiki, the official `Xinyuan-LilyGO/T-Embed-CC1101` repository (README, `docs/pinmap_cn.md`, schematic PDF, examples), and OpenELAB's engineering guide. Price, box contents, and SKU availability should be re-checked on the live page before publication. See [`references.md`](references.md).

The base board schematic is V1.0 (2024-07-29); the Plus nRF24 wiring is not fully established by that schematic. Items that require physical verification are marked **VERIFY** in [`hardware.md`](hardware.md).
