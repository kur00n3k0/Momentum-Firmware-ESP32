# Decision record

Phase 0 decisions. The measurements behind them are in [`bringup.md`](bringup.md).

| # | Topic | Decision | Reason |
| --- | --- | --- | --- |
| 1 | Build | Separate ESP-IDF CMake project in `ports/`, shared sources referenced in place | `fbt` stays untouched, no copies that drift apart |
| 2 | ESP-IDF | 5.5.x, pinned to v5.5.7 | Current 5.x line. 6.0.3 compiles, switching later is possible |
| 3 | Cores | Single core, `CONFIG_FREERTOS_UNICORE=y` | See below |
| 4 | Shared code | Changes in `furi/` need a guard or a default that keeps STM32 as is | Upstream merges, and the Flipper build |
| 5 | Allocator | ESP-IDF heap behind Furi semantics, for Momentum code only | See below |
| 6 | Thread stacks | Requested size × 2 + 1024 bytes, always internal RAM | Xtensa register windows and larger interrupt frames; the kernel requires internal RAM |
| 7 | Console | USB Serial/JTAG only, no UART | The default UART0 pins 43/44 are nRF24 CE and CS |
| 8 | UI | Keep the 128×64 canvas, scale 2.5× to 320×160 | Full width. 2× was too small on the device, blended pixels looked blurred. The middle one of 5 pixels is set when a neighbor is, so thin lines are always 3 wide |
| 9 | Input | Rotate: Up/Down. Push: OK. Side button: Back. Push and rotate: Left/Right | Everything reachable with one hand. One key press per 2 edges, that is one detent. Push and rotate is awkward, see 16 |
| 10 | NFC | After the first release, PN532 subset | Different chip class than the ST25R3916 |
| 11 | BLE | NimBLE below the `aci_*` functions of the STM32WB | See below |
| 12 | External apps | Built again for this chip with `tools/faps.py`, code runs from PSRAM | See below |
| 13 | LCD reset | Software reset, GPIO40 belongs to the speaker | Measured: the panel starts without a reset pin and ignores GPIO40 |
| 14 | Gauge | Never write the Flipper's 2100 mAh profile | The battery has 1300 mAh |
| 15 | Charger | Write 576 mA at every start | LilyGo allows 600 mA. The charger keeps whatever the last firmware set, 1280 mA on the test board |
| 16 | Screens and the encoder | Dialogs, buttons, settings lists, keyboard and one-row menus work without Left/Right | A dialog that ignored turn and push looked like a frozen device. In shared files behind `FURI_PORT_TEMBED`, objects for the Flipper stay the same |
| 17 | SD writes | Up to 3 attempts, starting the card again in between | Like the Flipper. The test card fails a write now and then |
| 18 | USB input | Receive interrupt off while the CLI is busy | The ESP-IDF driver drops data when its buffer is full. Now the host waits |
| 19 | Hidden options | RGB backlight, VGM and the certificates of the Flipper | They do not apply to this board |

| 20 | Sub-GHz signals | Reception with MCPWM capture, transmission with RMT | The receiver of the RMT ends at 32 ms of silence and can not deliver edges one by one |
| 21 | Region | No default, chosen with the CLI command `region` | The Flipper gets it from the mobile app. Without a region nothing is transmitted |
| 22 | USB devices | Own driver for the USB core below `libusb_stm32`, not TinyUSB | The ESP32-S3 has the same core as some STM32. All descriptors and classes of Momentum work unchanged |
| 23 | NFC | Replace `lib/nfc/nfc.c`, not the HAL below it. Raw frames with `InCommunicateThru` | Protocols, app and parsers stay shared. The register interface of the ST25R3916 can not be imitated |
| 24 | NFC emulation | Only what the chip can really do, the rest is hidden in the menus | See below |
| 25 | Encrypted keys | Protocols that need the key store of the Flipper, and U2F, are left out | The keys are in the Flipper's secure enclave |
| 26 | LED ring | Off or one steady color from the settings, no status LED. Red, green, blue and blinking of `furi_hal_light` do nothing | Wanted by the user. Eight blinking LEDs are too much |
| 27 | nRF24 | The radio is the "external module" of the Flipper for the apps. Bus and chip select per transfer, wake-up by NOP | See below |

## 27: nRF24

The external apps of the catalogue talk to an nRF24 on the GPIO header of the Flipper. They use the
SDK names `gpio_ext_pb2` (CE), `furi_hal_spi_bus_handle_external` and its `_extra` variant, and toggle
`handle->cs` around each transfer. Here the radio is on the board:

- `gpio_ext_pb2` is GPIO 43, the CE line. It is exported so the apps resolve it at load time.
- `gpio_ext_pc3` and `gpio_ext_pa4`, the two chip-select names, are not connected. Their writes do
  nothing, as the apps only park the pin they did not select.
- Both SPI handles select the radio with the peripheral on GPIO 44, eight clock cycles ahead of the
  first bit, like `hwdiag`. The select is only asserted while the transfer owns the bus, so the display
  and the card can use the bus in between.

The drivers keep their handle acquired from init to deinit. That would hold the bus for the whole
session on the Flipper, which is fine there because the display has a bus of its own; here the port
takes the bus per transfer instead.

The first transfers of a session sometimes return zeros even though the radio answers a moment
later. The acquire therefore clocks the radio with NOP commands until it returns a status. NOP
changes nothing, so it is safe on a radio that is not there as well.

Both `SpiDefault` and `SpiExtra` of Momentum's "NRF24 SPI" setting end at the same radio, so the
choice has no effect.

The main menu entry is a small app of the port, `nrf24_menu`, of type `MENUEXTERNAL`. It lists the
five applications by their path on the card, `apps/GPIO/NRF24`, because the loader only finds
external applications there by path. It queues itself behind the chosen application, so it is there
again when that one ends.

The apps switch on the 5 V OTG boost, as on the Flipper. The board does not need it; verify the boost
path before relying on it on battery.

## 3: single core

Furi treats critical sections, the scheduler lock and disabled interrupts as system-wide locks. With
two cores ESP-IDF applies the last two to the calling core only, so code that is correct on the Flipper
would have races here. The port plan suggested pinning all Furi threads to core 1. That helps between
Furi threads, but not against ESP-IDF tasks and interrupts on core 0.

The price is that the second core idles. Revisit it if Sub-GHz timing or Wi-Fi/BLE need it.

## 5: allocator

Momentum relies on `malloc` returning zeroed memory and crashing instead of returning NULL. ESP-IDF
drivers rely on the standard behaviour, for example by trying again elsewhere after NULL. The two are kept
apart at compile time with a force-included header, not with a global replacement.

## 11: Bluetooth

The Flipper talks to a second processor with about 30 functions, `aci_*` and `hci_*`, and gets events as
packets. `ble_aci.c` implements these on top of NimBLE. So the GAP, all services and profiles, the
Bluetooth service, its settings and the CLI command are the original sources, and apps can define their own
profiles. A HAL of its own would have replaced most of them.

- `ble_nimble.c` is the only file that knows NimBLE, the headers of both sides define the same names.
- The stack needs internal RAM, so it starts with the first advertisement and stops with the last one.
- The keys of paired devices are kept in RAM and saved by the Bluetooth service, like on the Flipper.
  NimBLE does not write to the flash.
- Starting the radio takes about 5 KB of stack, and any app can do it by turning on a beacon. So start and
  stop run in a thread of their own.
- Bluetooth takes one of the two interrupts of priority 3. The two interrupts of the infrared receiver
  share the other one.
- Not included: central role, scanning, radio tests, firmware updates of the radio.

## 12: external apps

- `tools/faps.py` links an app completely, only functions of the firmware stay open. Calls within the app
  are direct, and all that is left to adjust are 32-bit words. An object file, as on the Flipper, would need
  a loader that understands instructions, and calls have a range of 512 KB.
- The file format, the manifest and the relocation tables are those of the Flipper. The loader has four
  small changes behind `FURI_PORT_TEMBED`.
- Memory protection keeps the internal heap from being executed. PSRAM is mapped for both buses at
  once, the code is written at `0x3C...` and runs at `0x42...`.
- The list of functions is the one of the Flipper, `targets/f7/api_symbols.csv`, reduced to what the
  libraries define (`gen_api.py`). It is made after the libraries are built. The API version is the same, the
  hardware target 83 keeps ARM files out.
- Apps are compiled as C17. With C23, which the firmware uses, `()` means "no arguments" for GCC 14 and not
  for the compiler of fbt.
- The table keeps functions that the firmware itself does not use, with the JavaScript engine about
  128 KB.
- Apps get 4 KB of stack on top of the usual rule (twice the size and 1 KB). Many ask for as little as
  works on the Flipper, Minesweeper had 250 bytes left.

## 24: NFC emulation

In target mode the PN532 answers the selection itself and hands over the frames after it:

- The first byte of the UID is fixed to `08` and there are always four bytes. An emulation that shall only
  show a UID is useless with that.
- It checks and adds parity and CRC. Mifare Classic encrypts the parity bits, so it can not be emulated,
  and neither can nonces be collected from a reader.
- Answers of four bits are impossible. A missing NAK looks like an error to the reader as well, but writes
  to an emulated tag fail without the ACK.
- It also answers FeliCa readers unless the mode detector is switched off (`ModeDetOff`, register 0x6301).
  Phones then took the board for a FeliCa card and never asked for the emulated one.

On the I2C bus the chip does not acknowledge its address for a moment after it accepted a command. Writes
are repeated for this reason, without that an abort got lost.

## Known deviations from the Flipper

- The timer command queue holds 20 entries instead of 32, the ESP-IDF maximum.
- `furi_halt` reboots like `furi_crash` instead of halting, the watchdog would do it anyway.
- Time spent in interrupts is not measured, `furi_thread_list_get_isr_time` returns 0.
- Highest thread priority is 24 instead of 31.

## Prior art

[Sor3nt/Flipper-Zero-ESP32-Port](https://github.com/Sor3nt/Flipper-Zero-ESP32-Port) (reviewed at
`e6ec119`, archived since 2026-11-23) is a port of the Flipper firmware with this board as its default
target. It shows that the approach works, including a 2× scaled canvas and native apps.

It is used here as a source of facts only. The repository has no license file at its top level, and no
code was taken from it. Its README warns about third-party builds that contain malware.
