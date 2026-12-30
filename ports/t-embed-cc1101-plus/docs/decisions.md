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
| 27 | Web flasher | ESP Web Tools, served with the firmware from GitHub Pages | Downloads of GitHub releases can not be read by a web page, they come without CORS headers. ESP Web Tools and its version are pinned, nothing is loaded from other servers |
| 28 | Wi-Fi Marauder | The board's own ESP32-S3 radio behind a native backend, reached through a virtual serial channel | See below |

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

## 25: Converting apps for the Flipper

GitHub Pages only serves files, so a converter there has no compiler. Two ways were left: translating ARM into Xtensa
instructions in the browser, or interpreting ARM on the board. It interprets:

- A translator needs to tell code from data and to find all targets of jumps, a file without debug information does
  not say either. An interpreter only sees what is executed.
- Most apps wait for a key and draw with functions of the firmware, which stay native.

The result is an ordinary app with the interpreter in it. An interpreter in the firmware would save 17 KB per app, but
only work after an update, and both would have to be kept in step.

Findings:

- The release firmware of the Flipper is built without `configASSERT`. Several apps release a mutex of another thread
  or free something twice, and nobody noticed. Here it is a crash, so the converted apps are forgiven.
- Enumerations differ in more than their size. This repository has one modulation for Sub-GHz more than release
  mntm-012, all after it have another number.
- The callbacks for input events run on the stack of the input service. The interpreter keeps nearly everything on a
  stack of its own in the PSRAM, a level of calls takes 400 bytes of the native one.

Details are in `app_converter/README.md`.

## 28: Wi-Fi Marauder

The Flipper's `esp32_wifi_marauder` app talks to a second ESP32 that runs esp32_marauder over a
UART. This board already is an ESP32-S3, so the second chip is replaced by a backend in the
firmware that speaks the same text protocol on `esp_wifi`. The app is unchanged and built with
`tools/faps.py` like any other.

- There is no free external UART (pins 43/44 are the nRF24, decision 7), so a "serial channel"
  is virtual. `furi_hal_serial.c` implements the whole `furi_hal_serial` API: acquiring a
  channel and starting its receive callback brings up the backend, the app's transmit becomes a
  command, and the backend's answers reach the receive callback like a UART receive interrupt.
  The rest of the API (framing, direction, DMA) are safe no-ops.
- **Only apps that expect an external board keep the channel dead.** At
  `furi_hal_serial_async_rx_start`, a deny-list of the apps that talk to an external ESP over
  this port (Evil Portal, the CO2 logger, the serial bridges, the flasher) gets a channel that
  is not connected to anything: transmit goes nowhere and no radio starts. Everything else may
  bring up the Marauder backend. The rule is a deny-list because the loader names an app's
  thread after the FAP *file* when it is opened by path and after the manifest appid
  otherwise; an allow-list refused the Marauder app itself on the board.
- The receive callback contract is the one of an interrupt, not one byte per event: a Data
  event is raised once per batch from the backend, and inside it
  `furi_hal_serial_async_rx_available()` is true for every queued byte. The queue holds 4 KB.
  Both callback styles therefore work, the app's own byte-at-a-time parser and the
  `while(available()) read()` loops of the other apps. Delivering one callback per byte from
  the Wi-Fi task could not keep up with capture traffic.
- The radio needs internal RAM, and so does every thread stack (twice the requested size).
  With the driver defaults `esp_wifi_init` left too little for the backend's threads and for
  the 9 KB stack the CLI allocates per command, and the device crashed with "out of memory"
  (see bringup.md). Fewer RX and management buffers fix it; `SPIRAM_TRY_ALLOCATE_WIFI_LWIP`
  makes `esp_wifi_init` fail with ESP_ERR_NO_MEM on this board, so it stays off.
- Wi-Fi and Bluetooth do not run at the same time (coex stays off, decision 3, so the second
  core is not needed). The radio is on only while the app is open: the backend starts on
  `furi_hal_serial_async_rx_start` and stops on release. Each side refuses the other:
  `wifi_marauder_native_start` returns false while `ble_nimble_is_running()`, and
  `ble_nimble_start` returns false while `furi_hal_serial_backend_active()`.
- Scope: AP scan, station discovery while sniffing, AP/SSID/station lists and selection,
  deauthentication (broadcast, targeted with a channel, manual source/destination),
  beacon spam (the SSID list, random strings, the scanned APs and the built-in Rickroll set),
  probe-request flood, raw and PMKID packet capture streamed as a pcap, channel set and stop.
  The commands the app offers for the rest (BLE spam, airtag, GPS, evil portal, ping/ARP/port
  scan, joining a network, MAC spoofing, the remaining sniffers) answer with a one-line notice
  naming the reason instead of "Unknown command".
- `reboot` restarts the Wi-Fi stack, not the device: on the Flipper that command restarts the
  separate ESP, here it used to reboot the whole Flipper-like firmware under the running app.
- Deauthentication frames are rejected by the stock driver's `ieee80211_raw_frame_sanity_check`.
  `wifi_marauder_native.c` overrides it to return 0, the same workaround esp32_marauder uses.
  The library's copy is a strong symbol in the same object file as the 802.11 transmit path
  that esp_wifi needs, and `--gc-sections` cannot drop it (tried); `--wrap` does not help
  either, because the call inside `esp_wifi_80211_tx` is intra-object and never becomes an
  undefined reference (tried). So the firmware link gets `-Wl,--allow-multiple-definition` and
  the port's copy, first in link order, wins. The link reports no other duplicate symbol.
- The Flipper app powers the second ESP over the charger's 5 V boost (OTG) before it opens its
  view and waits for the charger to report it enabled, which this power driver never does.
  `tools/fap_compat.h` neutralizes `furi_hal_power_enable_otg/disable_otg/is_otg_enabled` for
  every FAP: the board has no such connector and the radio is its own chip.
- The pcap byte stream is wrapped in the `[BUF/BEGIN]`/`[BUF/CLOSE]` markers the app toggles
  on, and carries a libpcap global header plus records with link type 105 (IEEE 802.11).
  `rx_ctrl.sig_len` counts the 4 byte FCS and the record must not, so the payload length is
  `sig_len - 4`; frames whose `rx_state` reports a checksum error are dropped. Without that,
  Wireshark reports every captured frame as malformed.
- Command parsing, the frame builders and the pcap record format live in
  `wifi_marauder_protocol.c`, which includes no ESP-IDF header and is regression-tested on the
  host (`tools/test_marauder_protocol.py`, 175 checks). That is where the app's command
  grammar is pinned: `-a`/`-l`/`-r` for beacon sources, `-c`/`-s`/`-d` for targeted deauth,
  `-a`/`-s`/`-c` for list and select, `ssid -a -g/-n` and `ssid -r <index>`.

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
