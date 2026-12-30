# Bring-up report

Phase 0 measurements with the `hwdiag` firmware, on one board, 2026-12-29. The PCB revision was not read.

The firmware does not transmit and does not write to the fuel gauge or the SD card. It writes to the
charger only on request, see [Charge current limit](#charge-current-limit).

## Procedure

```sh
tools/build.sh hwdiag -p /dev/ttyACM0 flash
tools/hwdiag.py /dev/ttyACM0 0 --log bringup.log      # automatic checks
tools/hwdiag.py /dev/ttyACM0 L --log bringup.log      # then L, x, a, e, z one at a time
```

In a serial terminal, type `!` before the key. The board ignores everything else, so that text echoed
back by the host does not start checks.

Flashing replaces the firmware on the board. Keep a copy of the current one first:

```sh
esptool --port /dev/ttyACM0 read-flash 0 0x1000000 original.bin
```

## P0 checks

| # | Question | Keys | Result | Status |
| --- | --- | --- | --- | --- |
| 0 | Board identity | `i` | ESP32-S3 revision 0.2, 16 MB flash, 8 MB octal PSRAM at 80 MHz | Pass, PCB revision open |
| 1a | Does the panel start without a reset pin? | `L` | Yes, software reset is enough. The panel had been powered before, a start after a complete power-off was not tried | Pass |
| 1b | Is GPIO40 the panel reset? | `x` | No, the picture stays while GPIO40 is low | Resolved |
| 1c | Do speaker and display work together? | `a` | Clean tone, picture undisturbed | Pass |
| 2 | Is GPIO4 only the encoder? | `v`, `e` | Yes. 0 V with the contact closed, whatever the pull. With it open full scale, and about 2.3 V against the internal pull-down, which fits an external pull-up and not a battery divider | Pass |
| 2 | Encoder | `e` | 2 edges per detent (10 clicks, 20 edges, none invalid), clockwise counts up. Both buttons active low | Pass |
| 3 | Panel settings | `L` | Colours, outline and orientation correct with a gap of 35 | Pass |
| 4 | CC1101 | `c` | Part 0x00, version 0x14, register write ok | Pass |
| 4 | Antenna switch | `c` | No clear RSSI difference between the paths, there was no signal source for 315 or 433 MHz | **Open** |
| 5 | microSD on the shared bus | `s`, then `L` `s` | Mounts, also after the display was used | Pass |
| 6 | Charger, gauge, NFC | `b` | 0x24, 0x55 and 0x6b answer. PN532 firmware 1.6. Gauge: design capacity 1300 mAh, full charge 1172 mAh | Pass |
| 7 | Charge current | `b`, `w` | Limit was 1280 mA, now 576 mA. Gauge shows 335 mA at 93 % | Pass by register, not measured |
| 8 | Deep sleep | `z`, then `i` | Timer wakes after 20 s (cause 0x10), side button before that (0x4), no wake without a cause. Display, CC1101, nRF24 and microSD work afterwards | Pass, current not measured |
| 9 | nRF24 (P1, checked along the way) | `n` | CONFIG 0x08, SETUP_AW 0x03, STATUS 0x0e | Pass |

### Open items and how to work with them

| Item | Needed | Until then |
| --- | --- | --- |
| Antenna switch truth table | Remotes or a signal generator for 315, 433 and 868/915 MHz | Use the table from LilyGo's README, Bruce uses the same one. Check before the first transmission in Phase 3 |
| Real charge current | USB meter | Charger limit 576 mA |
| Sleep current | Ammeter in the battery line | No statement about standby time |
| Panel after a complete power-off | Battery disconnected or board switched off | Software reset, as in LilyGo's software |

### Charge current limit

The previous firmware had left the charger at 1280 mA, about twice the 600 mA LilyGo allows for this
battery. The charger keeps the value across resets and flashing. `w` sets it to
576 mA (`BOARD_CHARGE_LIMIT_MA`). The value is lost when the charger loses power, or when another firmware
sets its own, so the power driver of Phase 2 has to write it at every start.

## Phase 1 exit gate

| Check | Where | Result |
| --- | --- | --- |
| Smoke test, 16 groups | QEMU | Pass, 2026-12-29 |
| 45 s soak, no watchdog reset, no heap growth | QEMU | Pass: 188 rounds, 17109 checks, heap delta 0 |
| Crash, reboot, message kept | QEMU | Pass |
| Flipper build of `furi/core` unchanged | ARM GCC 12.3 | Pass: all 21 files give identical objects before and after, debug and release |
| Boots on the board, octal PSRAM, USB console | Board | Pass, 2026-12-29 |
| One hour soak | Board | **Skipped** on request, 2026-12-29. Stopped after 3 minutes: 812 rounds, no reset, free heap constant |

QEMU runs with quad PSRAM because its octal model crashes, and with a UART console. The `hwdiag`
firmware does not start in QEMU: ESP-IDF calibrates the ADC at boot, which is not emulated.

## Phase 2 and 3 exit gates

All on the board, 2026-12-29, with the card that came with it (2 GB, data of another firmware).

| Check | Result |
| --- | --- |
| Desktop, animations, menus, archive, passport, control panel, all settings pages | Pass |
| Picture and controls | Pass, judged by the user after the changes in decisions 8 and 16 |
| Battery values | Pass: 100 %, 4.17 V, health 90 %. Charging above 90 % is off because of the charge limit in the settings of the card |
| Backlight steps, display off after 30 s, wake by any key | Pass |
| Speaker, LEDs | Pass |
| Lock and unlock | Pass, PIN not tried |
| Asset pack and settings after a restart, clock after a restart | Pass |
| Automatic switch-off and switching on with the side button | Pass |
| Loop of 10 apps, about 1 minute | Pass: 160 launches, about 5 bytes less free heap per launch |
| Files of apps that do not exist | "App Not Found", as on the Flipper |
| 24 hour soak | **Not done** |

### Found on the way

- **Crash in the keyboard screen, also on the Flipper.** `text_input.c` drew text from an uninitialized
  buffer when it was redrawn after a reset, and the buffer was one byte too small for the cursor. Opening
  and closing the keyboard quickly crashed after 2 rounds, 255 rounds pass with the fix. This is the only
  change in behavior for the Flipper build.
- **The test card is slow.** Every small write takes 10 to 20 ms, some 200 ms: about 40 KB/s in small
  blocks, 290 KB/s in blocks of 4 KB. Unpacking 688 files took 7 minutes.
- `input send <key> short` already includes press and release. Sending those as well leaves screens
  waiting for a release.

## Phase 4 to 6 exit gates

On the board, 2026-12-29. There were no remotes to test with, and nothing was written to NFC cards.

| Check | How | Result |
| --- | --- | --- |
| Sub-GHz signals | `test_loopback`: 7 recordings sent and decoded again, radio off | Pass |
| Sub-GHz reception under load | 50 us pulses while the card and the screen are busy | Pass: none of about 100000 edges lost |
| Sub-GHz app | All screens. Noise -103 dBm at 433, 868 and 915 MHz | Pass |
| Sub-GHz with a real remote | Raw capture of a car key | Pass: read and replayed, the car reacted (user, 2026-12-29) |
| Infrared | `test_loopback_ir`: 14 protocols, received through a reflection of the own LED | Pass |
| Infrared with a real remote | Samsung TV | Pass (user, 2026-12-29) |
| Bad KB | A script of four lines on Linux, read back by the user | Pass |
| RPC over USB | Ping, device info, file list, end of session, on Linux | Pass. qFlipper does not know the USB ID |
| Windows | | **Not done** |
| NFC bus shared with the gauge | `test_nfc`: 630 frames and 1620 gauge readings in 5 s | Pass: no errors, longest gauge reading below 20 ms. Only the first run with a card had 12 errors and 278 ms, cause unknown, not seen again in more than 10 runs |
| Mifare Classic 1K | Blank card, app with dictionary | Pass: 32 keys, 16 sectors, 3 s, saved |
| Bank card | Type only | Pass: recognized as EMV 38 of 38 times while on the antenna |
| Emulation of an NTAG216 | Phone with NFC Tools | Pass: shows the link, answers after 6 ms |
| Emulation of a Type 4 tag | Phone, test code only | The phone selects the NDEF application. **Not tried in the app** |
| Writing to a card | | **Not done** |

### Transmission by a unit test

The first run of `test_subghz` keyed the transmitter at 433.92 MHz for less than a second.
`subghz_hal_async_tx_test` uses the real radio. In this port it runs in loopback since then.

### Unit tests that fail for other reasons

| Test | Reason |
| --- | --- |
| `test_subghz`: Acurite 592TXR | The protocol is not registered in Momentum |
| `test_subghz`: encoders of LinearDelta3, Legrand, Marantec24, Revers RB2 | Fail in the same way when the shared code runs on a PC |
| `test_subghz`: random signals | Expects a number that depends on the list of protocols, not examined further |
| `test_dialogs_file_browser_options` | The structure has one more field than the test expects |
| `test_rpc`: rename | Expects another error code than the shared code returns |
| `test_infrared`: projectors | Opens `projector.ir`, the file is called `projectors.ir` |

### Found on the way

- **The NFC scanner of the CLI crashed with bank cards.** `nfc_cli_format.c` had no name for EMV. Reading
  address 0 goes unnoticed on the Flipper. The entry is a change for the Flipper build too.
- Names are misleading: `NfcIso14443aShortFrameSensReq` is sent as WUPA (`52`) and `AllReqa` as REQA (`26`).
- The board makes noise of its own around 312 MHz, 12 times the crystal of the CC1101. It is just
  above the default trigger of the frequency analyzer.
- **The LED ring showed wrong colors or did not go out.** Red, green and blue were sent as three frames
  without the pause of 280 us after which WS2812 LEDs accept a new one, so they ignored the later frames.
  The buffer also had to be refilled every 29 us by an interrupt. Now there is one frame per color, with
  the pause in front, sent by DMA from a buffer that holds all of it.
- An LED ring that stays dark is the setting "LED Ring", which is off by default.
- The smoke test in QEMU fails when the computer is overloaded: a delay of 20 ms takes too long there.

## Bluetooth and external apps

| Check | Result |
| --- | --- |
| Builds: `board`, `board+unit_tests`, `hwdiag`, `smoke+qemu+quick`, `crashtest+qemu` | Pass |
| Emulator: `smoke+qemu+quick`, `crashtest+qemu` | Pass |
| Emulator: `elf_file.c` loads, runs and unloads a test app with C and C++ 20 times | Pass, heap unchanged. The emulator has no caches, so this says nothing about `furi_port_code_sync()` |
| All 223 files of `tools/faps.py` linked again at other addresses, compared with the relocation tables | Pass, 42 646 words, no difference |
| Bluetooth: start, fast and slow advertising according to the stack | Pass. Not checked with a receiver |
| Bluetooth: internal RAM | 37 KB while the radio is on, about 105 KB stay free |
| Bluetooth: switched off and on 8 times | Pass, memory unchanged |
| Bluetooth: beacon next to advertising, Bluetooth remote opened and closed | Pass |
| Bluetooth: pairing, mobile app, remote and Bad KB with a computer or phone, keys after a restart | **Open** |
| External apps: 118 opened and closed, screenshots of all with a screen | Pass, after the fixes below |
| External apps: Tetris loaded 6 times in a row | Pass, memory unchanged |
| JavaScript: `math.js`, `storage.js` from the CLI, `gui.js` on the screen | Pass |
| Apps for the Flipper and for another firmware of this board | Rejected, "Hardware target mismatch" |
| `test_loopback` and `test_loopback_ir` while Bluetooth advertises | Pass, up to 0.1 % of the Sub-GHz edges missed |
| 2.7 MB to the SD card over USB while Bluetooth advertises | Pass, after the fix below |

### Found on the way

- The coexistence of Wi-Fi and Bluetooth is on by default as soon as Bluetooth is. Its start hangs in the
  emulator, and there is no Wi-Fi, so it is off.
- `extra_beacon.c` kept its mutex when the radio reported an error, the next call would have waited forever.
  Fixed in the shared file, it is the same on the Flipper.
- `CONFIG_BT_CTRL_BLE_MASTER=n` removes all connections, not only the central role. The controller then
  refuses to advertise as connectable, and `bt hci_info` still said "advertising". Look at the log for that.
- The USB driver of ESP-IDF reports the host gone after four late ticks, counted since the last reconnection
  and not in a row. With Bluetooth that happened every few minutes. The CLI then restarted in the middle of a
  command, or its event queue overflowed and the board crashed. Now the host has to be gone for 300 ms.
- A crash during an upload to the SD card loses the current part of 64 KB, and `sd_sync.py` only notices at
  the end, by the checksum.
- Messages of ESP-IDF ended up in the middle of CLI output. While the CLI is open they go to its `log`
  command.
- Infrared reception crashed with Bluetooth on, there was no interrupt left.
- Apps that look for an external Sub-GHz module without checking that there is a driver for it crashed. The
  answer is "not connected" now.

## Wi-Fi Marauder

The board's own ESP32-S3 radio drives the unchanged `esp32_wifi_marauder` app through a native
backend and a virtual serial channel, see [`decisions.md`](decisions.md) 28.

| Check | Status |
| --- | --- |
| Firmware builds and flashes | Pass |
| `tools/faps.py` builds the app | Pass, 49 KB |
| Host regression test of parsing, frames, pcap, serial queue and ownership | Pass, 183 checks |
| QEMU smoke test, 45 s | Pass, 0 failed, heap delta 0 |
| App opens, dialog, menu | Pass on the board |
| Backend starts `esp_wifi`, worker thread runs | Pass: `wifi_init 0`, `wifi_start 0` |
| AP scan through the app | **Pass: 40 APs found** (`scanall` → `esp_wifi_scan_start`) |
| Station discovery, lists, selection | Not tried |
| Selection by SSID filter (`select -a -f "RIKKU_2G"`) | **Pass: 36 APs scanned, 1 matched** |
| Deauth against an own AP (`RIKKU_2G`, channel 1), script with scan → select → deauth 15 s | **Pass: no transmit errors, first run failed every frame with ESP_ERR_NO_MEM** |
| Beacon spam, probe flood | Not tried |
| Did a client actually drop | **Not verified**: no station list was taken before the attack, so a disconnect went unseen |
| Raw / PMKID sniff to a pcap that opens in Wireshark | Not tried |
| Wi-Fi refused while Bluetooth is on | Not tried (`ble=0` seen in the gate) |
| Opening Evil Portal does not start Wi-Fi | Not tried |

### What the board showed that the emulator cannot

Three failures only appear with the real radio, all fixed:

- **`esp_wifi_init` needs internal RAM.** Every thread stack also comes from internal RAM
  (twice the requested size, `FURI_CONFIG_THREAD_STACK_MALLOC`). With the driver defaults the
  app died with "out of memory" while `esp_wifi_init` ran or right after, and later a plain CLI
  command (`screen`, `top`) needed a 9 KB stack and crashed the device with the radio up.
  Fixed by fewer RX/management buffers (`CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM=6`,
  `DYNAMIC_RX_BUFFER_NUM=16`, `MGMT_SBUF_NUM=16`) and a lower
  `SPIRAM_MALLOC_RESERVE_INTERNAL`. `CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y` is the opposite
  of what helps here: with it `esp_wifi_init` returns ESP_ERR_NO_MEM (257) on this board.
- **Only the apps that expect an external board keep the channel dead.** The loader names the
  app's thread after the FAP *file* when the app is opened by path, so an allow-list of the
  Marauder appid refused the real thing. The rule is now a deny-list of the apps that talk to
  an external ESP (`evil_portal`, `co2_logger`, the bridges…), everything else may start the
  radio. `marauder_serial_is_owner()` in `wifi_marauder_protocol.c`, covered by the host test.
- **The Wi-Fi driver ran out of TX buffers.** With the RX buffers reduced but the dynamic TX
  pool left at its default, `esp_wifi_80211_tx` answered `ESP_ERR_NO_MEM` for every
  deauthentication frame of a 15 s attack: 58 KB of error lines in the log, 1440 of them.
  `CONFIG_ESP_WIFI_DYNAMIC_TX_BUFFER_NUM=6` fixed it, the same run then logged nothing.
- **The CLI could not afford its own commands.** A CLI command asks for 1 KB, the port turns
  that into 2 KB + 1 KB and takes it from internal RAM, and `top`/`screen` needed a 9 KB
  thread stack, which failed while the Wi-Fi driver held internal RAM and crashed the device.
  `cli_shell.c` caps what a command asks for at the port level (1536, which is the 4096 the
  same command gets on the Flipper). Every bring-up measurement here was taken while that was
  broken, so a `screen` during an attack could kill the device.
- **The app's own OTG ramp stalled it.** `furi_hal_power_enable_otg()` never reports back
  enabled on this charger, and the app waits in a loop with the GUI mutex held before it opens
  its view. The Flipper needs that 5 V for the second ESP, this board does not, so
  `tools/fap_compat.h` neutralizes the three OTG calls for every FAP.

The console log is muted while the CLI holds the USB port (`furi_port_log_set_console`), so
`FURI_LOG_*` from the backend is invisible during bring-up; the diagnostics above were read
through a file on the card and removed afterwards.

### To check on the board

### To check on the board

- Ask the user to connect and unlock the board (it has a PIN), then flash `board` and sync the
  FAP from `build/faps/sdcard`.
- Before any transmission (deauth, beacon, probe) ask the user and use their own AP as the target.
- If sniffing still drops packets, raise `RX_RING_SIZE` in `furi_hal_serial.c` or lower the
  capture batch cost in the Wi-Fi receive callback.
- If `esp_wifi` fails to start for lack of internal RAM, lower `CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM`
  and `CONFIG_ESP_WIFI_DYNAMIC_RX_BUFFER_NUM` in `sdkconfig.defaults`.
