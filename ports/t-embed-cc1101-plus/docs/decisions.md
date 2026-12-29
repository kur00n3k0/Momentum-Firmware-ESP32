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
| 11 | BLE | After the first release | Needs a new stack, and memory |
| 12 | External apps | After the first release, built-in apps only | `.fap` files are ARM code, they need a new toolchain target and loader |
| 13 | LCD reset | Software reset, GPIO40 belongs to the speaker | Measured: the panel starts without a reset pin and ignores GPIO40 |
| 14 | Gauge | Never write the Flipper's 2100 mAh profile | The battery has 1300 mAh |
| 15 | Charger | Write 576 mA at every start | LilyGo allows 600 mA. The charger keeps whatever the last firmware set, 1280 mA on the test board |
| 16 | Screens and the encoder | Dialogs, buttons, settings lists, keyboard and one-row menus work without Left/Right | A dialog that ignored turn and push looked like a frozen device. In shared files behind `FURI_PORT_TEMBED`, objects for the Flipper stay the same |
| 17 | SD writes | Up to 3 attempts, starting the card again in between | Like the Flipper. The test card fails a write now and then |
| 18 | USB input | Receive interrupt off while the CLI is busy | The ESP-IDF driver drops data when its buffer is full. Now the host waits |
| 19 | Hidden options | RGB backlight, VGM and the certificates of the Flipper | They do not apply to this board |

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
