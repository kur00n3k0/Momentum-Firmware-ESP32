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
