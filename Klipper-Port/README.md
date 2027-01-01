# polydye-firmware

Firmware for the **PolyDye** full-colour inkjet mod by cooljjj33 ([cooljjj33/PolyDye](https://github.com/cooljjj33/PolyDye)): an ESP32-S3 main board, a CD4504 cartridge driver board and an HP 63/302/123/803 cartridge, which print ink between white filament layers. PolyDye's own firmware drives a Marlin printer as a G-code host. This is an independent implementation for the same boards that runs them as a second **Klipper** MCU instead, on an Ender 3 with a Sprite extruder, together with the Klipper add-on [polydye-klipper](https://github.com/Brett-D/polydye-klipper).

## Where it comes from

- **Hardware facts** come from continuity checks and photos of the boards, and from the stock `firmware.bin` (the Feb 2025 build that came on the board): the GPIO map, the LCD_CAM bus set-up, the DMA chunk size, the partition table and the boot behaviour. [`hardware/README.md`](hardware/README.md) tags each fact with its source (`[FW]`: read from the binary's disassembly).
- **The stock firing** was learned from that binary's behaviour and reproduced: the `color_b_late` timing, the 2.857 MHz bus clock, the drive strengths and the random spit pattern. No code from the stock firmware or its web UI was copied or translated. Upstream published its source on 2026-11-29 (NCL-1.0) and it wasn't used; a comparison found code in common only in the Sprite_tm waveform generator that both start from.
- **The Klipper link** speaks Klipper's serial protocol. Its protocol core is an independent rewrite (December 2026) by AI coding agents, from a behaviour specification and Klipper's protocol documentation. A comparison with Klipper's source found no copied code; [`PROVENANCE.md`](firmware/components/klipperlink/PROVENANCE.md) says how the core was written and what the comparison does and doesn't show.
- **The cartridge driver** starts from Sprite_tm's (Jeroen Domburg's) Beer-ware [printercart_simple](https://github.com/Spritetm/printercart_simple), as PolyDye's does. Those files keep its notice.

## Status

| Area | State |
|---|---|
| Hardware reverse engineering | Done for the main board and the main↔daughter ribbon. See [`hardware/`](hardware/README.md) |
| Firmware (`firmware/`) | Bring-up, console, SD and Wi-Fi; the cartridge driver (LCD_CAM bus, column player, safety check, self-test); the Klipper link over USB, the pass store and the data port; firmware updates over USB with automatic rollback, from the PolyDye page in Mainsail. See [`firmware/README.md`](firmware/README.md) |
| On a printer | Printing on Brett's Ender 3 (Klipper, Pi 3) since 2026-11-23: test pages, alignment and offset prints on paper and PLA, and first colour prints (a lettered cube, boxes, owls, a dome) with visible defects still being worked on. The last build run on the printer was board firmware `fb12ee3` (2026-11-30) |
| Klipper add-on ([polydye-klipper](https://github.com/Brett-D/polydye-klipper)) | One-command install: the `[polydye]` Klipper add-on (the board is a second Klipper MCU), a PolyDye page in Mainsail's sidebar, a plug-in toggle (normal printing when the board is unplugged), calibration and test macros, and a post-processor for colour prints from OrcaSlicer |
| Toolhead mount (`hardware/mount/`) | Parametric design for the Sprite Pro: the cartridge on the right side, on the motor's side holes, with the BLTouch unchanged (ink passes along Y). Also a gantry-end clamp, a cradle for upstream's main-board case, a cartridge wiper and a tray for the daughter board. In use on Brett's printer since November 2026 with upstream's first-version `Cartridge Holder.stl`, which the mount needs; a holder of our own was tried and dropped. See its README |

Changes made after 2026-11-30 have passed the host tests and the Klipper integration test with simulated boards, but haven't run on a printer yet. That includes the rewritten Klipper link.

## Known issues

- **Intermittent cartridge contact.** The pogo pins of the interface board don't always meet the cartridge's pads. It shows as nothing printing, only some colours or nozzle bands printing, or the wrong colours (pads bridged one over). It changed with each reseat and was lost again after printing plastic. When nothing prints, run `PD_CONTACT_CHECK` on paper first: it prints a map that names the pad that isn't contacting. Then reseat the cartridge, tap the interface board into line, clean the pads and pins with IPA, and check again. It happened with upstream's first-version `Cartridge Holder.stl` and needs a mechanical fix; upstream's newer `Cartridge Holder V2` ("better pogo contact") hasn't been tried yet.
- **"no reply from the PolyDye data port"** now and then during uploads, with USB up and the board running. The add-on retries 3 times. The cause is unknown.
- **The board hung after a cartridge swap** with the power on (2026-11-29): Klipper stopped at "Starting serial connect" and the board dropped off USB until the box and the Pi were power-cycled. Swap cartridges with the power off. The board also lost power twice on 2026-11-30 (cause unknown); `POLYDYE_STATUS` gives the reason for the board's last reset.

More, about printing, in the add-on's README ("Known issues").

## Ground rules

- **Independent implementation.** Don't copy or translate code from the stock PolyDye firmware, its web UI or upstream's published source. The stock binary may be used to learn hardware facts and behaviour, and to say so where it is used.
  - Starting point for the cartridge driver: Sprite_tm's Beer-ware licensed [printercart_simple](https://github.com/Spritetm/printercart_simple). Keep its licence notice on ported files.
- **Never commit** flash dumps, `firmware.bin` or `www.bin` from PolyDye, or anything containing Wi-Fi credentials.
- **Nozzle safety:**
  - F3 (IO48) and F5 (IO17) fire the nozzle heaters. They must be LOW from reset and only ever pulsed by the DMA waveform.
  - First bring-up runs with the cartridge **removed**.

## Hardware quick reference (all verified by continuity on 2026-11-15)

Full schematics of all three boards and how they're wired: [`hardware/SCHEMATICS.md`](hardware/SCHEMATICS.md), or everything in one PDF, [`hardware/PolyDye_Schematics.pdf`](hardware/PolyDye_Schematics.pdf).

| ESP32-S3 GPIO | Function | Ribbon J5 pin |
|---|---|---|
| IO10 / IO18 / IO8 | D1 / D2 / D3 (9 V after level shift) | 8 / 4 / 2 |
| IO9 | CSYNC (9 V) | 6 |
| IO21 / IO11 / IO12 / IO47 / IO14 | S1 / S2 / S3 / S4 / S5 (16 V) | 11 / 10 / 12 / 9 / 13 |
| IO13 | DCLK (16 V) | 14 |
| IO48 / IO17 | F3 → PWRA / F5 → PWRB nozzle fire (via pulse limiter) | 7 / 5 |
| IO15 / IO16 / IO6 / IO7 / IO4 / IO5 | SD CLK / CMD / D0 / D1 / D2 / D3 (4-bit SDMMC) | n/a |
| IO39 | SD card detect (input, pull-up), active-low: 0 = card present. Verified 2026-11-15 | n/a |
| IO1 | Boost enable for both rails: HIGH turns on the low ("9 V") and high ("16 V") rails. Verified 2026-11-15 | n/a |
| IO38 / IO40 | LEDs D6 / D8, active-high. Verified 2026-11-15 | n/a |
| IO19 / IO20 | Native USB to J7. The stock firmware used it as a USB **host** to the printer; this firmware makes it a USB **device** for the Pi (Klipper link + data port). J7's VBUS is isolated from the board's 5 V in both directions (B5; only a weak ~2.5 V leak from the D+ pull-up shows on it), so J4 powers the board and J7 carries data | n/a |

Other connectors:
- **J5 power:** pin 1 = +3V3, pin 3 = GND.
- **J1 programming header:** 1 EN, 2 RXD0, 3 TXD0, 4 IO0, 5 GND.
- **J6:** pin 1 = high rail ("16 V", measures **12.6 V**), pin 2 = low rail ("9 V", measures **7.6 V**), pin 3 = GND. Unloaded, boost on, 2026-11-15.

"9 V" and "16 V" are the rail names from Sprite_tm's reference design. PolyDye actually runs them at about 7.6 V and 12.6 V.

Flashing over J1 with an FT232 (3.3 V, DTR→1 kΩ→IO0, RTS→1 kΩ→EN) works with esptool's automatic reset:

```
python -m esptool --chip esp32s3 --port COM7 chip-id
```

## Capturing the cartridge bus with a logic analyzer

This checks what actually reaches the cartridge, after the level shifters. Keep the cartridge out.
- **Analyzer:** the inputs must take 13 V. The D lines swing to 7.6 V, the S lines, DCLK and the fire lines to 12.6 V. The Alientek DL16 (±40 V inputs) is fine; a 5 V-only analyzer is not.
- **Where:** at the FFC breakout, with the flat cable unplugged from the interface board. Connect the analyzer's ground to a breakout GND pin.
  - PWRA and PWRB are the fire stage's outputs, not copies of F3/F5. Each F3/F5 trigger starts a pulse, which lasts as long as the pulse limiter and the load let it. Unloaded, or with 1 kΩ, they stay high for the whole column. With about 260 Ω to GND each, you see one pulse per trigger, about 4–5 µs long. Label them PWRA/PWRB in the channel map; use F3/F5 only when probing the daughter board's header (pins 7 and 5), where the trigger is checked word for word against the 2.9 µs limit.
- **ATK-Logic or DSView settings:**
  - threshold 3.5 V for the cable's lines. If you also probe F3/F5 at the daughter board's header (pins 7 and 5), they're 3.3 V logic straight from the ESP32: a 3.5 V threshold never sees them, so capture them with a threshold of about 1.6 V (a separate capture, or a channel group with its own threshold);
  - 100 MHz, buffer mode;
  - about 10 ms deep: 1 M samples, about 10 spit columns;
  - trigger on DCLK falling. Before you know which pin is DCLK, trigger on a rising edge of any pin your continuity map ties to a CD4504 output.
- **Run:** start the capture, then run the spit test, from the PolyDye page or with `POLYDYE_SPIT SECONDS=2 PATTERN=all CONFIRM=1`. The checker knows `all` only: the stock and random patterns change every column. With `all`, D1–D3 stay LOW, so the checker can't tell them apart.
- **Check:** export all channels as CSV, then run `python tools/la_check.py capture.csv --map channels.yaml`. It needs numpy.
  - The map names each analyzer channel (`0: DCLK`, `7: unknown:J21`). See the script's help.
  - Without a map, every channel is matched against every signal, and the matching map is printed. `--write-map channels.yaml` saves it.
  - It reports the bus clock, each line's edges and pulses, the packet structure from DCLK and CSYNC, and the fire pulse widths. It also checks whether each line carries the words the firmware sends for the template, pulse and pattern, and gives the first mismatch per line. All of these are auto-detected unless you give `--template`, `--pulse` or `--pattern`.
- **Decoder:** `tools/sigrok-decoder/polydye` decodes the bus live in ATK-Logic, DSView, PulseView and sigrok-cli.
  - It shows packets, nozzle data, CSYNC and fire pulses, and flags edges that aren't where the selected template puts them.
  - To install it, copy the `polydye` folder next to the other decoders: the `decoders` folder in ATK-Logic's or DSView's install directory, or `%LOCALAPPDATA%\libsigrokdecode\decoders` (Windows) or `~/.local/share/libsigrokdecode/decoders` for PulseView.
  - Then add the PolyDye decoder and pick the template (`color_b_late`, `black_a` or `black_b`) and the pulse.

The expected words come from the firmware's own code. `firmware/test/host/la_ref.c` generates `tools/sigrok-decoder/polydye/reference.py`, and the host tests fail if it's out of date.

## Licence

The firmware, the hardware files and the docs are under the **Noncommercial Copyleft License 1.0** ([LICENSE](LICENSE)), the licence upstream PolyDye uses for its own source. Brett-D holds the copyright; commercial use needs his written permission. [NOTICE.md](NOTICE.md) lists which licence covers each part:
- The cartridge waveform code ported from Sprite_tm's printercart_simple keeps its Beer-ware notice.
- The parts that import Klipper's or sigrok's code are GPLv3 ([LICENSES/GPL-3.0.txt](LICENSES/GPL-3.0.txt)): the Klipper integration test (`firmware/test/klippy/`), `tools/polydye_link_check.py` and the sigrok decoder.
- The Klipper add-on is a separate repository with its own licences.

Until 2026-12-31 this repository was GPLv3. Copies published under GPLv3 before then stay GPLv3.
