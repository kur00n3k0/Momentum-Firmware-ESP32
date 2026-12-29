# Hardware dossier — LilyGo T-Embed CC1101 Plus

**Scope:** everything needed to write a board support package and a Furi HAL for this device.
**Rule:** values marked **VERIFY** are contradictory or absent in the public sources and must be confirmed on hardware before they are relied on.

## 1. Product identity and variants

| Item | Value | Source |
| --- | --- | --- |
| Product name | T-Embed CC1101 Plus ESP32-S3 Sub-GHz RF & 2.4G Dev Device | LilyGo product page |
| Base board | T-Embed CC1101 (V1.0 hardware, 2024-07-29) | LilyGo repo / schematic |
| Plus difference | Adds an onboard nRF24L01 2.4 GHz radio; otherwise the same board | LilyGo product page; OpenELAB; Bruce board comments |
| Variants | **K268** internal Sub-GHz antenna; **K268-01** external antenna | LilyGo product page / OpenELAB |
| Box contents | Board, NFC tag, 4 screws; external-antenna variant adds 3 antennas | LilyGo product page extraction |
| Listed price | US$63.02 (at time of research) | LilyGo product page extraction |
| Dimensions | 97.5 × 39 × 31 mm | LilyGo wiki / retailer |
| Enclosure | Transparent shell; external-antenna case routes antennas differently | LilyGo / OpenELAB |
| Expansion | Grove/QWIIC: one I²C (SDA 8 / SCL 18), one UART (TX 43 / RX 44), 3.3 V logic | LilyGo wiki / pin map |
| Storage | microSD, FAT32; vendor-tested SanDisk ≤32 GB | LilyGo README FAQ |

The product page was rate-limited during research; treat price, rating (4.07/5 from 87 reviews), and box contents as time-sensitive. The **hardware** facts below are corroborated by the official GitHub repository and schematic.

## 2. Core specifications

| Subsystem | Specification |
| --- | --- |
| MCU | ESP32-S3-WROOM-1, dual-core Xtensa LX7 up to 240 MHz |
| Flash | 16 MB (N16R8 module) |
| PSRAM | 8 MB, OPI (octal) PSRAM |
| Wireless | Wi-Fi 802.11 b/g/n (2.4 GHz), Bluetooth 5 LE |
| Display | 1.9-inch ST7789V IPS TFT, 170 × 320, SPI, colour |
| Sub-GHz | CC1101 transceiver, 300–348 / 387–464 / 779–928 MHz |
| 2.4 GHz | nRF24L01 (Plus only), separate from CC1101 |
| NFC | PN532, 13.56 MHz, I²C address 0x24 |
| IR | IR transmitter and receiver |
| Audio | I²S speaker amplifier (MAX98357A class), PDM microphone |
| Storage | microSD over SPI |
| Power | 3.7 V 1300 mAh Li-Po; BQ25896 charger; BQ27220 fuel gauge |
| Charging | Vendor limit 600 mA for this assembly |
| UI | Rotary encoder with push switch; separate user/back button |
| Lighting | 8 × WS2812 addressable RGB LEDs; LCD backlight PWM |
| USB | USB-C, native ESP32-S3 USB (D− GPIO19, D+ GPIO20) |
| Touch | **None supported** by vendor firmware; schematic has unpopulated/unused touch nets |
| LoRa | **None**; `BOARD_LORA_*` macros are legacy aliases for the CC1101 path |

## 3. Block diagram

```
                         ┌──────────────────────────────────────────┐
                         │ ESP32-S3-WROOM-1 (N16R8)                  │
                         │  2× LX7 @ 240 MHz, 16 MB flash, 8 MB PSRAM│
                         │  Wi-Fi 2.4 GHz + BLE 5                    │
                         └───────┬──────────┬───────────┬───────────┘
                                 │          │           │
             ┌───────────────────┘          │           └───────────────────┐
             │                              │                               │
   ┌─────────▼─────────┐          ┌─────────▼─────────┐          ┌──────────▼─────────┐
   │ Shared SPI bus    │          │ Shared I²C bus    │          │ Direct GPIO / I²S  │
   │ SCK 11 MOSI 9     │          │ SDA 8  SCL 18     │          │                    │
   │ MISO 10           │          │                   │          │ Encoder A4 B5 key0 │
   ├───────────────────┤          ├───────────────────┤          │ Button GPIO6       │
   │ LCD   CS 41       │          │ PN532   0x24      │          │ IR TX 2 / RX 1     │
   │ SD    CS 13       │          │ BQ27220 0x55      │          │ WS2812 GPIO14 ×8   │
   │ CC1101 CS 12      │          │ BQ25896 0x6B      │          │ Backlight GPIO21   │
   │ nRF24 CS 44 CE 43 │          │ Grove/QWIIC       │          │ Speaker I²S 46/40/7│
   └───────────────────┘          └───────────────────┘          │ Mic PDM 39/42      │
                                                                  │ USB D−19 D+20      │
                                                                  │ PWR_EN GPIO15      │
                                                                  └────────────────────┘
```

The single shared SPI bus is the defining board constraint. The display, SD card, CC1101, and nRF24 all use SCK 11 / MOSI 9 / MISO 10 and separate chip selects. Only one device may drive MISO at a time, and every driver must park the other chip selects high before starting a transaction.

## 4. Complete pin map

### 4.1 Bus and system pins

| Signal | GPIO | Notes |
| --- | --- | --- |
| SPI SCK | 11 | Shared by LCD, SD, CC1101, nRF24 |
| SPI MOSI | 9 | Shared |
| SPI MISO | 10 | Shared; all peripherals must tri-state when CS is high |
| I²C SDA | 8 | Shared by PN532, BQ27220, BQ25896, Grove/QWIIC |
| I²C SCL | 18 | Shared |
| UART TX | 43 | Grove/QWIIC UART; also nRF24 CE on some configs |
| UART RX | 44 | Grove/QWIIC UART; also nRF24 CS on some configs |
| USB D− | 19 | Native ESP32-S3 USB |
| USB D+ | 20 | Native ESP32-S3 USB |
| Power enable | 15 | `PWR_EN`; switches the 3.3 V rail that feeds CC1101 and WS2812 |
| User/back button | 6 | Active low; also deep-sleep wake source |
| Battery voltage sense | 4 | Not present: measured, the pin only carries encoder A. Use the BQ27220 gauge |

### 4.2 Display (ST7789V)

| Signal | GPIO | Notes |
| --- | --- | --- |
| CS | 41 | |
| DC (A0) | 16 | |
| SCK | 11 | Shared SPI |
| MOSI | 9 | Shared SPI |
| MISO | 10 | Shared SPI; usually not needed for write-only panel |
| Backlight | 21 | PWM; schematic names the driver `AW9364` / net `BL_EN` |
| Reset | 40 | Not usable: the schematic says `LCD_RES → IO40`, but the panel ignores GPIO40 (measured). Use the software reset; GPIO40 is the speaker LRCLK |
| Resolution | 170 × 320 | Portrait native; rotate 90° for the 320 × 170 landscape UI |

Panel controller is ST7789V (some sources say ST7789; the init sequence is compatible). The panel is write-only in practice; MISO is shared with other devices.

### 4.3 Sub-GHz CC1101

| Signal | GPIO | Notes |
| --- | --- | --- |
| CS | 12 | Schematic net `HPD_CS` |
| SCK | 11 | Shared SPI |
| MOSI | 9 | Shared SPI |
| MISO | 10 | Shared SPI |
| GDO0 | 3 | Used for asynchronous TX data and RX data in some modes |
| GDO2 | 38 | Second GDO; used for RX in some configurations |
| SW1 | 47 | Antenna band switch |
| SW0 | 48 | Antenna band switch |
| Supply | VCC3V3 | Gated by `PWR_EN` GPIO15 |

Antenna switch truth table (vendor and Bruce agree):

| Band | SW1 (47) | SW0 (48) |
| --- | --- | --- |
| 315 MHz (300–348) | 1 | 0 |
| 434 MHz (387–464) | 1 | 1 |
| 868/915 MHz (779–928) | 0 | 1 |

The switch selects a matching network; it does not change the CC1101's synthesizer range or legal limits. Switching takes roughly 10 ms to settle in Bruce's implementation.

### 4.4 nRF24L01 (Plus only)

| Signal | GPIO | Notes |
| --- | --- | --- |
| CS | 44 | Shares the Grove UART RX pin |
| CE | 43 | Shares the Grove UART TX pin |
| SCK / MOSI / MISO | 11 / 9 / 10 | Shared SPI |
| IRQ | not connected | Poll the status register |
| Supply | VCC3V3 | Gated by `PWR_EN` |

The nRF24 and Wi-Fi/BLE both use 2.4 GHz. Do not expect them to coexist gracefully; treat them as mutually exclusive for serious RF work.

### 4.5 microSD

| Signal | GPIO | Notes |
| --- | --- | --- |
| CS | 13 | |
| SCK / MOSI / MISO | 11 / 9 / 10 | Shared SPI |
| Card detect | none documented | Presence may be inferred by mount attempts |

Bruce initializes SD at 4 MHz and parks LCD CS, CC1101 CS, SD CS, and nRF24 CS high before mounting. The same sequence is required here.

### 4.6 NFC PN532

| Signal | GPIO | Notes |
| --- | --- | --- |
| SDA | 8 | Shared I²C |
| SCL | 18 | Shared I²C |
| RST / power-down | 45 | Schematic net `RF_RST`; PN532 pin `RSTPD_N` |
| IRQ | 17 | PN532 IRQ |
| I²C address | 0x24 | 7-bit |
| RF | 13.56 MHz | ISO14443A/B, FeliCa; no ISO15693, no 125 kHz |

The PN532 is a high-level NFC controller with its own firmware. It is not register-compatible with the Flipper's ST25R3916.

### 4.7 Rotary encoder and buttons

| Signal | GPIO | Notes |
| --- | --- | --- |
| Encoder A | 4 | Measured: 2 edges per detent, external pull-up, no battery divider (the product page lists one) |
| Encoder B | 5 | |
| Encoder push | 0 | Also the ESP32 BOOT strapping pin; do not hold at reset |
| User/back button | 6 | Active low; deep-sleep wake |
| Backlight | 21 | PWM |

Encoder decoding needs quadrature logic; the two phases cannot be treated as independent Up/Down buttons.

### 4.8 Infrared

| Signal | GPIO | Notes |
| --- | --- | --- |
| IR TX / enable | 2 | Schematic net `IR_EN` |
| IR RX | 1 | Schematic net `IR_RX` |

No dedicated IR receiver chip is documented; the receiver is a demodulating module or a direct photodiode with software carrier handling. Verify the electrical interface and carrier behaviour.

### 4.9 Audio

| Signal | GPIO | Notes |
| --- | --- | --- |
| Speaker BCLK | 46 | I²S bit clock to MAX98357A |
| Speaker LRCLK / WCLK | 40 | **VERIFY:** shared with LCD reset net |
| Speaker DIN | 7 | I²S data |
| Speaker connector | J4 | 2-pin speaker header, not a GPIO |
| Mic data | 42 | PDM data |
| Mic clock | 39 | PDM clock; OpenELAB identifies the mic as SPM1423 |

The MAX98357A does not require MCLK. Bruce's board file lists an `mclk` of 39 in the speaker bus, but that overlaps the microphone clock; treat MCLK as unused unless the schematic proves otherwise.

### 4.10 LEDs and feedback

| Signal | GPIO | Notes |
| --- | --- | --- |
| WS2812 data | 14 | 8 LEDs, GRB order (Bruce), 5 V/3.3 V level per board |
| Backlight | 21 | PWM, shared with display |
| Vibration motor | none | No motor on this board |

### 4.11 Power management

| Signal / device | Address / GPIO | Notes |
| --- | --- | --- |
| BQ25896 charger | I²C 0x6B | Same chip family as Flipper Zero |
| BQ27220 fuel gauge | I²C 0x55 | Same chip family as Flipper Zero |
| Battery | 3.7 V, 1300 mAh | Vendor charge limit 600 mA. The charger keeps the limit set by the previous firmware, 1280 mA on the test board: set it at every start |
| `PWR_EN` | GPIO15 | Gates 3.3 V to CC1101 and WS2812 |
| Deep-sleep wake | GPIO6, active low | Bruce uses `esp_sleep_enable_ext0_wakeup(GPIO_NUM_6, LOW)` |
| PMIC shutdown | BQ25896 | Bruce's `hal_pmic_shutdown()` |

## 5. Bus topology and its consequences

### 5.1 One SPI bus, four devices

Momentum's Flipper target has **two** SPI buses:

- `furi_hal_spi_bus_d`: display and SD card.
- `furi_hal_spi_bus_r`: CC1101, NFC, external module.

The T-Embed has **one** bus for LCD, SD, CC1101, and nRF24. Consequences:

- The SPI HAL must own a single host with per-device `spi_device_handle_t` configurations (clock, mode, CS).
- A bus mutex must serialize transactions. A long SD write can delay a display flush and vice versa.
- Every driver must park all other CS lines high before talking. Bruce does this explicitly at boot and relies on `acquireSPIBus()` for later arbitration.
- The display at 80 MHz, SD at 4–25 MHz, and CC1101 at ~6–10 MHz cannot share one clock configuration. Reconfigure per transaction or use ESP-IDF's per-device clock.
- MISO is shared. If any device drives MISO while its CS is low, bus contention results. Check for external buffers or series resistors on the board.

### 5.2 One I²C bus, four consumers

PN532, BQ27220, BQ25896, and the Grove/QWIIC port share SDA 8 / SCL 18. Consequences:

- Power-service transactions and NFC transactions must be serialized with a mutex.
- PN532 operations can be long; do not hold the I²C lock across a full NFC transaction if the power service needs the gauge.
- The Flipper's power service uses a dedicated I²C bus. On this board it shares with NFC; the port must add locking and generous timeouts.
- The PN532 reset line (45) is separate; power-down is controlled by a PN532 command, not by cutting the bus.

### 5.3 Shared pins

| Pin | Function A | Function B | Rule |
| --- | --- | --- | --- |
| 43 | Grove UART TX | nRF24 CE | Not simultaneous |
| 44 | Grove UART RX | nRF24 CS | Not simultaneous |
| 40 | LCD reset (net `LCD_RES`) | Speaker LRCLK | **VERIFY**; likely mutually exclusive |
| 4 | Encoder A | Battery voltage sense (product page) | Use gauge; do not use ADC on this pin |
| 0 | Encoder push | BOOT strapping | Do not hold during reset |
| 39 | Mic clock | Speaker MCLK (Bruce config) | MCLK likely unused |
| 21 | LCD backlight | — | PWM only |
| 15 | `PWR_EN` | — | Must be high before CC1101/LED use |

## 6. Power tree and sleep behaviour

```
USB-C VBUS ──► BQ25896 ──► Li-Po 3.7 V 1300 mAh ──► regulators ──► 3.3 V rails
                    │                                              │
                    └── I²C 0x6B (status/config)                   ├── ESP32-S3
                                                                   ├── LCD / SD / PN532
                                                                   └── PWR_EN (GPIO15) ──► CC1101 + WS2812
BQ27220 gauge (I²C 0x55) monitors the cell
```

Observed Bruce behaviour, which is a good reference:

- Set `PWR_EN` high early, before CC1101 or LED use.
- Initialize the BQ25896 and BQ27220 over I²C.
- For deep sleep: show a countdown, power down the PN532 and CC1101, put the panel to sleep, drive `PWR_EN` low, enable ext0 wake on GPIO6 (active low), then `esp_deep_sleep_start()`.
- For screen-off (not deep sleep): reduce CPU frequency to 80 MHz, fade the backlight, send the panel sleep command, and disable watchdogs.
- For shutdown: use the BQ25896 shutdown path.

Momentum's power service also supports "insomnia" (prevent sleep), charge suppression, OTG boost, battery health, and a soft power-off. The BQ25896 supports boost/OTG; verify whether the T-Embed's inductor and connector are rated for it before exposing OTG.

## 7. Radio capabilities and limits

### 7.1 CC1101

- Frequency ranges: 300–348 MHz, 387–464 MHz, 779–928 MHz (hardware bands).
- Modulations used by Momentum: OOK/ASK, 2-FSK, GFSK, MSK.
- Antenna path selected by SW0/SW1; settle delay ~10 ms.
- Maximum range is vendor-claimed at ~50 m with the matching antenna; do not treat this as a link budget.
- Transmit power and duty cycle must comply with local regulations. Momentum's region service is relevant but does not replace legal review.

### 7.2 nRF24L01

- 2.4 GHz GFSK packet radio, separate from CC1101.
- CS 44, CE 43, no IRQ; polling required.
- Shares the 2.4 GHz band with Wi-Fi and BLE. Coexistence is poor; use one at a time.
- Momentum has no nRF24 subsystem today. This is a new feature, not part of the port.

### 7.3 PN532

- 13.56 MHz reader/writer.
- ISO/IEC 14443A and 14443B, FeliCa, and NFC-DEP (ISO18092) depending on firmware.
- No ISO15693 (vicinity) support.
- No 125 kHz LF support.
- Mifare Classic authentication and read/write are possible through PN532 commands, but raw nonce collection for attacks such as mfkey32 may not be exposed. Measured: the raw exchange works and exposes nonces when reading. Nonces from a reader are impossible.
- Card emulation is limited to PN532 target mode; arbitrary UID/frame control is not equivalent to the ST25R3916. Measured: UID `08 xx xx xx`, whole bytes with correct parity only.
- I²C host protocol adds latency; do not expect the same timing margins as the Flipper's SPI NFC front end.

### 7.4 Wi-Fi / BLE

- ESP32-S3 provides Wi-Fi and BLE 5 on the same 2.4 GHz radio.
- Momentum's Flipper BLE stack is STM32WB-specific; the port must use NimBLE.
- Wi-Fi is not part of Momentum's core feature set. It can be added later for update/download or new apps.

### 7.5 Infrared

- TX on GPIO2, RX on GPIO1.
- The ESP32-S3 RMT peripheral is the natural TX/RX engine: carrier generation and edge capture with 1 µs or finer resolution.
- Verify the TX driver topology (direct GPIO vs transistor) and the receiver's demodulation.

## 8. Display and UI implications

- Native panel is 170 × 320 portrait; use landscape 320 × 170 by rotating 90°.
- Momentum's UI is a 128 × 64 1-bit framebuffer. It cannot use the panel's full resolution without a redesign.
- The port shows it at 2.5×: 320 × 160, the full width, with 5 px above and below. Integer 2× scaling (256 × 128) was tried first and leaves a wide dark frame that looks bad on the real device.
- Two canvas pixels become five panel pixels. The middle one is dark when any of its neighbours is, so all thin lines are 3 px wide. Mixed colours for the middle pixel looked blurred on the panel.
- Colour mapping: `ColorWhite` and `ColorBlack` become theme foreground/background colours; `ColorXOR` remains a 1-bit inversion. Icons are 1-bit masks and render cleanly.
- The 5 px margins are lit in the background colour. They are too small for a clock or input hints.
- The panel has no touch. All interaction is the encoder and the back button.
- The backlight is PWM on GPIO21; use LEDC. Panel sleep commands `0x10`/`0x11` are supported by ST7789.

## 9. Mechanical, electrical, and expansion

- 97.5 × 39 × 31 mm; transparent shell.
- 3.3 V logic on all expansion headers; do not apply 5 V to GPIO.
- Grove/QWIIC: one I²C port (8/18) and one UART port (43/44), 3.3 V/GND.
- microSD: FAT32, vendor-tested SanDisk ≤32 GB. Larger or exFAT cards may work but are not guaranteed.
- USB-C: native USB 2.0 full-speed; programming and charging; can act as CDC/HID.
- No LoRa, no 125 kHz RFID, no iButton, no vibration motor, no touchscreen.
- 3D models and schematics are in the LilyGo repository under `3D_files/` and `hardware/`.

## 10. Comparison with Flipper Zero

| Capability | Flipper Zero | T-Embed CC1101 Plus | Port impact |
| --- | --- | --- | --- |
| MCU | STM32WB55RG, Cortex-M4F, 1 MB flash | ESP32-S3, 2× LX7, 16 MB flash | New toolchain/HAL |
| RAM | 256 KB SRAM | 512 KB SRAM + 8 MB PSRAM | More headroom, different heap model |
| Display | 128×64 1-bit LCD | 170×320 colour IPS | Logical canvas + upscale |
| Input | Up/Down/Left/Right/OK/Back | Encoder + push + Back | Encoder decode + modifier |
| Sub-GHz | CC1101 | CC1101 | Reuse protocol stack |
| NFC | ST25R3916 | PN532 | Subset only |
| LF RFID | 125 kHz | none | Unsupported |
| iButton | 1-Wire | none | Unsupported |
| IR | TX/RX | TX/RX | New RMT backend |
| USB | STM32 USB FS | ESP32-S3 USB FS | TinyUSB |
| BLE | STM32WB BLE 5 | ESP32-S3 BLE 5 | NimBLE rewrite |
| Battery | ~2100 mAh (gauge config) | 1300 mAh | New gauge profile |
| Charger/gauge | BQ25896/BQ27220 | BQ25896/BQ27220 | Reuse drivers |
| Storage | microSD | microSD | Same FatFS model |
| Feedback | Vibro, piezo, RGB LED, backlight | No vibro, I²S speaker, 8× WS2812, backlight | Map/no-op |
| Apps | ARM `.fap` | Xtensa, no FAP loader yet | Internal apps first |
| Update | DFU/qFlipper | ESP-IDF OTA/esptool | Replace updater |

## 11. Hardware verification checklist

Run these before writing the BSP; each can invalidate a design assumption. The P0 checks were run on
2026-12-29. Open are the antenna switch (4) and the current measurements (7, 8). Results, the `hwdiag`
firmware and the procedure are in [`ports/t-embed-cc1101-plus/docs/bringup.md`](../../../ports/t-embed-cc1101-plus/docs/bringup.md).

### P0 — blocks bring-up

1. **LCD reset vs speaker LRCLK on GPIO40.** Power the board, hold the panel in reset via GPIO40, and confirm the panel initializes. Then play I²S audio and check whether the display resets or glitches. If they conflict, choose one of:
   - drive LCD reset only at boot and release the pin before audio;
   - keep the pin as LRCLK and use a soft reset or tie the panel reset high;
   - confirm the schematic net is a documentation error.
2. **Encoder A vs battery voltage sense on GPIO4.** Confirm the encoder works while the ADC is not used. Use the BQ27220 for battery data.
3. **Panel initialization sequence.** Confirm ST7789V vs ST7789, inversion, colour order (RGB/BGR), and offset (170×320 vs 172×320).
4. **CC1101 antenna switch.** Verify the SW0/SW1 truth table on all three bands and measure receive sensitivity. Confirm the switch settles before TX.
5. **SD card mounting on the shared bus.** Confirm that parking LCD CS, CC1101 CS, nRF24 CS, and SD CS high allows reliable mounts, and that display traffic does not corrupt SD transfers.
6. **PMIC/gauge addresses and gauge profile.** Confirm 0x6B and 0x55 respond, read design capacity, and check whether the gauge is pre-provisioned for 1300 mAh. Do not write Flipper's 2100 mAh profile.
7. **Charge current.** Measure charge current and confirm it is ≤600 mA. Check BQ25896 configuration.
8. **Deep-sleep wake.** Confirm GPIO6 wakes the board, `PWR_EN` behaves, and current draw is acceptable.

### P1 — blocks features

9. **nRF24 wiring on the Plus.** Confirm CS44/CE43, no IRQ, and that the Grove UART is not in use at the same time.
10. **IR TX drive and RX demodulation.** Confirm carrier frequency, range, and whether the RX path is active-low.
11. **Speaker and microphone.** Confirm I²S pins, sample rates, amplifier enable, and PDM mic clock/data.
12. **WS2812 count/order and power.** Confirm 8 LEDs, GRB order, and current budget; the ring may be powered from the switched 3.3 V rail.
13. **USB OTG/CCID.** Confirm whether the BQ25896 boost path is populated and rated.
14. **Backlight driver.** Confirm PWM polarity, frequency, and the AW9364 enable behaviour.
15. **Button polarity and pull-ups.** Encoder push (GPIO0) and back (GPIO6) are active low in Bruce; confirm.

## 12. Design conclusions from the hardware

1. Treat the board as a **single-SPI-bus, single-I²C-bus** system. Bus arbitration is a first-class subsystem, not an afterthought.
2. Keep the Flipper's **128×64 logical UI**. The colour panel is an output device, not a reason to rewrite the GUI.
3. Reuse the **CC1101 protocol stack**; replace only the device backend.
4. Reuse the **BQ25896/BQ27220 drivers**; replace the battery profile and the I²C locking.
5. Do not promise **NFC parity, LF RFID, iButton, vibration, or FAPs** in the first release.
6. GPIO40 belongs to the speaker and GPIO4 to the encoder; both suspected conflicts were ruled out on real hardware.
