# Bruce as a reference implementation

**Repository:** `https://github.com/BruceDevices/firmware`
**Revision studied:** `2b6ba4d` (2026-11-12, Bruce 1.17)
**Board environment:** `lilygo-t-embed-cc1101` (also `lilygo-t-embed` for the non-CC1101 variant)

Bruce is a mature, actively maintained ESP32 firmware that supports this exact board. It is the best available public example of the complete bring-up sequence: power rail, PMIC/gauge, shared SPI arbitration, ST7789 panel, encoder, CC1101 with antenna switch, PN532, IR, audio, LEDs, USB HID, and deep sleep.

It is **not** an architectural template for Momentum. Bruce is a monolithic Arduino application with a cooperative main loop and a single input task. Momentum is a preemptive Furi/FreeRTOS system with services, records, scenes, and a retained GUI. Use Bruce to learn the hardware, not to copy the software structure.

**License warning:** Bruce is AGPL-3.0; Momentum is GPL-3.0. Do not copy Bruce source into Momentum without a licensing review. Pin assignments, register values, and bus sequences are factual interface information; reimplement the code in Momentum's style.

## 1. Build and flash model

| Item | Bruce setting |
| --- | --- |
| Framework | Arduino for ESP32 via PlatformIO (`framework = arduino`) |
| Platform | `pioarduino` `platform-espressif32` 55.03.39, Arduino core 3.3.9/3.3.10 class |
| Board | `esp32s3` with `board_build.arduino.memory_type = qio_opi` |
| Flash | 16 MB, `custom_16Mb.csv` partition table |
| PSRAM | OPI PSRAM enabled (`BOARD_HAS_PSRAM=1`) |
| USB | Native USB CDC on boot (`ARDUINO_USB_CDC_ON_BOOT=1`, `ARDUINO_USB_MODE=1`) |
| HID | `USB_as_HID=1` for BadUSB |
| Display | `TFT_eSPI`/vendored `DisplayDrivers`, ST7789, 170×320, HSPI |
| Output | Single `.bin`; flashed with `esptool.py ... write_flash 0x00000` or the Bruce web flasher |

The board env (`boards/lilygo-t-embed-cc1101/lilygo-t-embed-cc1101.ini`) is the authoritative list of feature gates:

- `T_EMBED_1101=1`
- `GAUGE_BQ27220`
- `HAS_ENCODER`, `HAS_ENCODER_LED`, `HAS_RGB_LED`, `HAS_SPEAKER`, `HAS_MICROPHONE`
- `USB_as_HID=1`
- `ROTATION=3`, `PIN_POWER_ON=15`
- `CC1101_SW1_PIN=47`, `CC1101_SW0_PIN=48`
- `PN532_RF_REST=45`, `PN532_IRQ=17`
- `DBQ27220_I2C_SDA=8`, `DBQ27220_I2C_SCL=18`
- `RGB_LED=14`, `LED_TYPE=WS2812B`, `LED_ORDER=GRB`, `LED_COUNT=8`
- `DEEPSLEEP_WAKEUP_PIN=6`, `DEEPSLEEP_PIN_ACT=LOW`

## 2. Board initialization sequence

The board file is `boards/lilygo-t-embed-cc1101/interface.cpp` (397 lines). Its `_setup_gpio()` at line 59 performs the sequence a Momentum BSP must reproduce:

1. **Describe the buses** in the global `bruceConfigPins` structure:
   - system I²C and Grove I²C: SDA 8, SCL 18
   - UART/GPS: RX 44, TX 43
   - IR: TX 2, RX 1
   - generic SPI: SCK 11, MISO 10, MOSI 9
   - CC1101: SCK 11, MISO 10, MOSI 9, CS 12, GDO0 3, GDO2 38
   - nRF24: SCK 11, MISO 10, MOSI 9, CS 44, CE 43
   - SD: SCK 11, MISO 10, MOSI 9, CS 13
   - speaker: BCLK 46, WS/LRCLK 40, DIN 7, MCLK 39 (MCLK questionable)
   - microphone: CLK 39, DATA 42, type PDM
2. **Drive `PWR_EN` (GPIO15) high.** This powers the CC1101 and the WS2812 rail.
3. **Park all chip selects high before any bus use:** CC1101 CS 12, LCD CS 41, SD CS 13, nRF24 CS 44. This is essential on the shared bus; otherwise the SD card fails to initialize.
4. **Put the nRF24 in standby:** drive CE (43) low.
5. **Start the system I²C bus** on SDA 8 / SCL 18.
6. **Initialize the PMIC and gauge:**
   - BQ25896 at 0x6B
   - BQ27220 at 0x55, design capacity 1300 mAh
7. **Select the default RF modules:** CC1101 over SPI, PN532 over I²C.
8. **Initialize the encoder** (A 4, B 5, push 0; Back 6).
9. **After the TFT is initialized**, attach PWM to the backlight (GPIO21) and set brightness.

The distinction between `_setup_gpio()` and `_post_setup_gpio()` matters: the panel must exist before PWM is attached to the backlight.

## 3. Display

Bruce uses a vendored `TFT_eSPI`/`DisplayDrivers` wrapper, not LVGL for the main UI (LVGL is only a test/demo).

- Panel: ST7789, 170 × 320 native, landscape via `ROTATION=3`.
- SPI: HSPI, `SPI_FREQUENCY=80000000`, `SPI_READ_FREQUENCY=20000000`.
- Backlight: GPIO21, LEDC PWM, gamma curve in `src/hal/bright/bright.cpp`.
- Sleep: `panelSleep(bool)` in `src/core/display.cpp` sends ST7789 `SLPIN` (0x10) / `SLPOUT` (0x11) and gates further drawing.
- Global dimensions: `tftWidth`/`tftHeight` in `src/main.cpp` around lines 156–163; after rotation the UI is 320 × 170.
- Drawing is immediate-mode: modules call `tft.drawString`, `fillRect`, etc., and own their layout.

For Momentum, the important lesson is not the library but the **panel timing and orientation**: init at 80 MHz on the shared HSPI bus, rotate 90°, and use PWM on GPIO21 for brightness. Momentum's display backend can use ESP-IDF `esp_lcd` instead of TFT_eSPI.

## 4. Input

Bruce treats the board as having four logical actions:

- encoder rotation one way → `PrevPress`
- encoder rotation the other way → `NextPress`
- encoder push → `SelPress`
- Back button → `EscPress`

Implementation:

- `src/hal/inputs/encoder.cpp` uses the `RotaryEncoder` library with interrupts on A and B.
- A dedicated input task (`taskInputHandler()` in `src/main.cpp`, around lines 84–110) calls `InputHandler()` every 10 ms.
- `hal_encoder_poll()` accumulates detents, applies a 200 ms guard between movement and select, and treats a held select as `LongPress`.
- The back button is read directly; it is also the deep-sleep wake pin.
- GPIO0 is both the encoder push and the BOOT strapping pin. Bruce never holds it during reset.

This validates the electrical interface but not the UX. Momentum needs six logical keys (Up, Down, Left, Right, OK, Back), and the board physically provides only rotate, push, and Back. The port must add a mapping/modifier layer; see [`port-plan.md`](port-plan.md).

## 5. Power, charging, and sleep

Relevant files:

- `src/hal/power/pmic.cpp` — BQ25896 wrapper.
- `src/hal/power/gauge.cpp` — BQ27220 wrapper.
- `src/core/powerSave.cpp` — dimming and light sleep.
- `boards/lilygo-t-embed-cc1101/interface.cpp` — `checkReboot()`, `powerOff()`, `powerDownNFC()`, `powerDownCC1101()`, `isCharging()`.

Behaviour:

- **Dim/screen off:** after a configurable timeout, reduce brightness, then fade out and send the panel sleep command. CPU drops to 80 MHz and watchdogs are disabled while asleep.
- **Deep sleep:** hold Back for 3 seconds. The UI shows a countdown; on expiry Bruce powers down the PN532, puts the CC1101 to sleep, sends the panel to sleep, drives `PWR_EN` low, configures ext0 wake on GPIO6 (low), and calls `esp_deep_sleep_start()`.
- **Restart:** hold Back + encoder push for 5 seconds; `ESP.restart()`.
- **Shutdown:** `hal_pmic_shutdown()` on the BQ25896.
- **Charging status:** read from the BQ27220/BQ25896, not from an ADC divider.
- **Battery:** 1300 mAh design capacity is a Bruce constant; the gauge itself may already be configured by LilyGo.

This sequence is directly useful: the port's `furi_hal_power_off()` and `furi_hal_power_sleep()` should shut down PN532, CC1101, panel, and `PWR_EN` in the same order, then wake on GPIO6.

## 6. Storage and the shared SPI bus

`src/core/sd_functions.cpp` (`setupSdCard()`, line 51) shows the bus problem clearly:

- The display owns HSPI.
- SD may be on the same pins as the display (it is, on this board: 11/9/10).
- Bruce calls `acquireSPIBus(sck, miso, mosi)`; if the returned bus is the display's, it mounts SD on that same bus at 4 MHz.
- If SD is on a different bus, it starts a dedicated SPI instance.
- Before mounting, all chip selects are parked high.
- LittleFS is used for internal configuration; the SD card is mounted at `/sd` (Bruce's path) with FatFS.

Momentum's storage service expects `/ext` for the SD card and `/int` for internal data. In the current Momentum tree, `/int` is mapped to `/ext/.int` on the SD card (`storage_processing.c` around line 607). The port therefore needs one FatFS volume, not two.

## 7. CC1101 and the antenna switch

Relevant files:

- `src/modules/rf/rf_utils.cpp` — `initRfModule()` line 237, `initCC1101once()` line 372, `setMHZ()` line 391.
- `src/modules/rf/rf_send.cpp`, `emit.cpp`, `rf_jammer.cpp` — TX by toggling GDO0.
- `src/modules/rf/rf_listen.cpp` — RX by GPIO interrupt on GDO0.
- `src/modules/rf/rf_utils.cpp` line 551 — `setup_rf_rx()` creates an ESP32 RMT RX channel at 1 MHz for raw capture.

Initialization:

1. Acquire the SPI bus that owns pins 11/9/10.
2. Configure the CC1101 driver with SCK/MISO/MOSI/CS and GDO0 = GPIO3.
3. Reset and verify the part number.
4. Validate the frequency against 300–348 / 387–464 / 779–928 MHz.
5. Set modulation (OOK/ASK for the generic profile), packet format (asynchronous serial), RX bandwidth, and data rate.
6. Select the antenna path with SW1/SW0 and wait ~10 ms.
7. For TX: set GDO0 as output, set PA, `SetTx()`.
8. For RX: set GDO0 as input, `SetRx()`.
9. For raw RX: attach an RMT RX channel to GDO0 at 1 µs resolution.
10. For raw TX: toggle GDO0 from a high-priority task (Bruce) or generate the waveform with RMT (recommended for Momentum).

Lessons:

- The CC1101 register layer is standard; Momentum already has `lib/drivers/cc1101.c`.
- The antenna switch is board-specific and must be applied on every frequency change, including hopping.
- The shared SPI bus means CC1101 register access must be serialized with display and SD traffic.
- RMT at 1 MHz is adequate for Bruce's raw capture; Momentum's Sub-GHz timing may benefit from a higher resolution (e.g., 2 MHz or the RMT source clock divided to 0.5 µs).

## 8. PN532

Relevant files:

- `src/modules/rfid/` — PN532-based RFID/NFC stack.
- `boards/lilygo-t-embed-cc1101/interface.cpp` — `powerDownNFC()` line 219.
- `lib/Adafruit-PN532` — I²C host driver.

Bruce:

- Initializes PN532 over the shared system I²C at 0x24, with reset on 45 and IRQ on 17.
- Uses high-level PN532 commands (`InListPassiveTarget`, `InDataExchange`, `TgInitAsTarget`, etc.).
- Powers the PN532 down before deep sleep by probing it, calling `begin()`, and issuing `powerDown()`.
- Supports 13.56 MHz cards only; no 125 kHz and no ISO15693.

Lessons for Momentum:

- PN532 is a controller with its own protocol engine. It cannot satisfy Flipper's `furi_hal_nfc` register-level API.
- A PN532 port must be a new high-level NFC backend, not a drop-in replacement.
- Expect feature loss: raw framing, arbitrary UID emulation, ISO15693, and some attack primitives are not available.

## 9. IR, audio, LEDs, nRF24, USB, Wi-Fi/BLE

| Feature | Bruce implementation | Lesson for Momentum |
| --- | --- | --- |
| IR TX/RX | `IRremoteESP8266` on GPIO2/1 (`src/modules/ir/`) | Use ESP32 RMT; do not port the STM32 timer/DMA code |
| Speaker | I²S to MAX98357A, BCLK 46 / LRCLK 40 / DIN 7 (`src/modules/others/audio*`) | Replace the piezo PWM backend with an I²S tone generator |
| Microphone | PDM, CLK 39 / DATA 42 | Not used by Momentum core; potential recorder app |
| RGB LEDs | FastLED, WS2812, GPIO14, 8 LEDs, GRB (`src/core/led_control.cpp`) | Map `furi_hal_light` channels to the ring; respect current budget |
| nRF24 | RF24 library, CS44/CE43, polling (`src/modules/NRF24/`) | Not part of Momentum; new feature later |
| USB HID | Native USB HID (`USB_as_HID=1`, `Bad_Usb_Lib`) | TinyUSB HID in the port |
| USB CDC | Arduino USB CDC on boot | TinyUSB CDC for CLI/RPC |
| Wi-Fi | ESP32 Arduino Wi-Fi + web UI | Not in Momentum core; optional later |
| BLE | NimBLE-Arduino | NimBLE rewrite; defer |

## 10. Runtime architecture (and why it does not transfer)

Bruce's runtime is:

```
setup()
  board pins, display, storage, config, Wi-Fi/BLE as configured
  create input task

loop()
  run current module / menu
  draw to the global tft
  handle navigation flags

input task (10 ms)
  poll encoder and buttons
  update global PrevPress / NextPress / SelPress / EscPress
  handle power-save timers
```

Properties:

- One global display object and one global pin configuration.
- Immediate-mode drawing; each module owns its screen.
- Modules are synchronous and often block the loop.
- Navigation is global flags, not an event queue.
- No service records, no scenes, no per-app threads.
- Configuration is a global `BruceConfig` persisted to LittleFS/JSON.

Momentum's runtime is the opposite:

- Furi threads and message queues.
- Services publish records (`gui`, `loader`, `storage`, `dialogs`, …).
- Apps are event-driven with `ViewDispatcher` and `SceneManager`.
- The GUI is retained: views draw into a 128×64 canvas, then commit.
- Apps have manifests and stack sizes.
- The kernel owns scheduler startup.

The hardware lessons transfer; the software architecture does not. This is why the port should reuse Momentum's services and apps, and replace only the board/HAL layer.

## 11. Lessons that change the port design

1. **Park every CS before touching the bus.** The shared SPI bus is real; the SD card will not mount otherwise.
2. **Power the rail before the radio.** `PWR_EN` GPIO15 gates CC1101 and LEDs.
3. **Do not use GPIO4 for battery sensing.** The encoder owns it; the gauge provides battery data.
4. **Treat GPIO40 as contested.** LCD reset and speaker LRCLK are the same net in the schematic. Verify before designing audio + display coexistence.
5. **The encoder is not a D-pad.** Momentum needs a mapping layer, not a pin-for-pin translation.
6. **Deep sleep is an explicit peripheral sequence,** not just `esp_deep_sleep_start()`.
7. **PN532 is a different NFC world.** Plan for a subset or an external ST25R3916, not parity.
8. **Arduino libraries hide bus and timing details.** Momentum needs ESP-IDF drivers with explicit transactions and locks.
9. **Bruce's board file is a good bring-up checklist.** Reproduce its order: rail, CS parking, I²C, PMIC, gauge, panel, encoder, radio.
10. **Do not copy AGPL code.** Reimplement against the hardware facts and the vendor datasheets.

## 12. File index

| Path | Why it matters |
| --- | --- |
| `boards/lilygo-t-embed-cc1101/interface.cpp` | Complete board init, power-down, deep sleep, encoder |
| `boards/lilygo-t-embed-cc1101/lilygo-t-embed-cc1101.ini` | Authoritative pin and feature flags |
| `src/main.cpp` | Input task, global display dimensions, loop structure |
| `src/core/display.cpp` | ST7789 sleep/wake, brightness, drawing helpers |
| `src/core/powerSave.cpp` | Dimming, screen-off, CPU frequency |
| `src/core/sd_functions.cpp` | Shared-SPI SD mounting and bus arbitration |
| `src/core/bus_HAL.cpp/.h` | `acquireSPIBus()`, I²C leases, bus conflict handling |
| `src/hal/inputs/encoder.cpp` | Encoder decode and navigation flags |
| `src/hal/power/pmic.cpp`, `gauge.cpp` | BQ25896/BQ27220 wrappers |
| `src/hal/bright/bright.cpp` | LEDC backlight PWM |
| `src/modules/rf/rf_utils.cpp` | CC1101 init, antenna switch, RMT RX |
| `src/modules/rf/rf_send.cpp`, `emit.cpp` | CC1101 TX by GDO0 toggling |
| `src/modules/rfid/` | PN532 high-level NFC |
| `src/modules/ir/` | IRremoteESP8266 usage |
| `src/modules/others/audio*` | I²S speaker/audio |
| `src/core/led_control.cpp` | FastLED WS2812 ring |
| `src/modules/NRF24/` | nRF24L01 usage |
| `lib/Adafruit-PN532/` | PN532 host driver reference |
| `include/DisplayDrivers_User_Setup.h` | Display defaults bridge |
| `lib/TFT_eSPI/User_Setups/` | Panel setup headers |

## 13. What to take, what to leave

**Take:**

- Pin assignments and alternate-function conflicts.
- Power-up and CS-parking order.
- Antenna switch truth table and settle delay.
- PMIC/gauge addresses and deep-sleep sequence.
- Shared-bus arbitration requirements.
- Encoder debounce and select-guard timings.
- Panel rotation, brightness, and sleep commands.

**Leave:**

- Arduino/PlatformIO build system.
- Global immediate-mode UI.
- Cooperative main loop and global navigation flags.
- Any copied AGPL source.
- PN532 assumptions that do not match Momentum's NFC stack.
