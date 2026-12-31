# Bring-up report: logic analyzer at the cartridge cable (2026-11-22)

**Verdict:** with no cartridge fitted, everything measured from the main board to the far end of the cartridge flat cable matches the firmware's intended waveform. All 10 logic lines carry it word for word, and the F3/F5 fire triggers leave the firmware as clean 1.78 µs pulses. Into a 260 Ω test load, the fire stage turns each trigger into a separate PWRA/PWRB pulse. Nothing was measured with a cartridge fitted, so the fire pulse length and energy into a real heater, and the boost rails under that load, are still open. The cartridge still doesn't fire. The suspects are the interface board's pin-to-pad routing, pogo contact or alignment, the cartridge itself, and the boost rails under load (sections 5 and 6).

## Setup

| Item | Value |
|---|---|
| Firmware | ad55cc0 (2.9 µs fire cap), Klipper add-on v0.0.0-14 |
| Test | `POLYDYE_SPIT SECONDS=5 PATTERN=mid CONFIRM=1`: template color_b, pulse 6 words (1.80 µs), our bus clock (3.333 MHz nominal, 3.25 measured) |
| Analyzer | Alientek DL16 Plus (MCU v1.9, FPGA v2.22), 50 MHz, 16 channels, immediate captures timed inside the spit |
| Probe point | FPC-16P 0.5 mm breakout on the interface-board end of the flat cable (cable unplugged from the interface board, no cartridge) |
| Checker | `tools/la_check.py` from PR #20, fed with change-only CSV exports |

## 1. Cable pin map

Pins found by continuity (ground and the two AO3401 drains) and by matching every captured line against every signal.

- **Pin numbers are the breakout's own silkscreen labels**, not positions in a photo. The header is 2×8: odd pins 1–15 on the bottom row with pin 1 at the right, even pins 2–16 on the top row with 16 at the left. The FPC connector's silkscreen marks 16 at its left end (photo below).
- **Where:** the breakout was on the interface-board end of the flat cable, with the cable inserted exactly as it normally plugs into the interface board. The daughter-board end stayed in J1.
- **Anchors:** four pins are tied by continuity to known board nodes, whichever way the cable runs. 9 and 16 go to GND (U2 pin 8), 6 to the Q4 (AO3401) drain = PWRB, and 15 to the Q3 drain = PWRA. The rest come from signal identification (match 1.00).
- **Not known:** which side the cable's contacts face. If the breakout moves to the daughter-board end (section 6), re-anchor with the same four pins (the GND pair and the Q3/Q4 drains) before reusing this map: a reversed or mirrored cable flips it (see [`hardware/SCHEMATICS.md`](../../../hardware/SCHEMATICS.md) checks C5 and D2).

![Breakout pin numbering](breakout_pins.jpg)

| Pin | Signal | Pin | Signal |
|---|---|---|---|
| 1 | S4 | 9 | **GND** |
| 2 | S1 | 10 | S3 |
| 3 | D1 | 11 | DCLK |
| 4 | S5 | 12 | D3 |
| 5 | CSYNC | 13 | TS or ID (not driven by the board) |
| 6 | **PWRB** (Q4 drain) | 14 | D2 |
| 7 | S2 | 15 | **PWRA** (Q3 drain) |
| 8 | TS or ID (not driven by the board) | 16 | **GND** |

Pins 8 and 13 have nothing driving them. With nothing on the end of the cable, they pick up a copy of their neighbour by crosstalk: pin 8 copies S2, and pin 13 copies D3. At a 5 V threshold only the driven line of each pair still toggles, which is how 7/8 and 12/13 were told apart. With a cartridge fitted, these are presumably the cartridge's sense lines (TS = temperature sense, ID).

## 2. Logic lines: correct

![One column at the cable end](fig1_column.png)

`la_check.py` with `channels_logic.yaml` matches all 10 signals at 1.00 with **0 differing words**, across 40 complete columns. Packet structure is as expected: 14 packets per column, 4 DCLK pulses of 2 words per packet, and CSYNC once per packet with 5 in the last (full output in `la_check_logic.txt`, capture in `capture_logic_cap_1795414811909_2883.csv`).

The same lines still toggle with full edge counts at a 5 V threshold. So the CD4504 outputs swing well above the 4.9 V boost-off level, and U1/U2 run from the boost during the spit.

![U2 passes DCLK](fig4_u2_dclk.png)

Probed directly at U2 (CD4504): pin 14 in and pin 15 out carry DCLK edge for edge. The output lags by 100–140 ns.

## 3. Fire stage: correct into a test load

F3/F5 were probed at the daughter board's 2×7 header (pins 7 and 5), straight from the firmware: **14 pulses of 1.78 µs per column, every 10.5 µs**, exactly as designed.

![Fire stage](fig3_fire_stage.png)

![Two packets with fire pulses](fig2_packets.png)

| Load on PWRA/PWRB | Threshold | What the analyzer shows |
|---|---|---|
| none (open cable) | 1.6 V | High through the whole spit, including the 860 µs gaps between columns |
| 1 kΩ to GND | 1.6 / 3 / 5 V | One high of 161 / 154 / 148 µs per column: a single pulse lasting the whole column |
| 260 Ω to GND | 5 V | **14 separate pulses per column, 4.2–5.1 µs wide**, each starting with its F3/F5 trigger |

With no load or a light one, the drain node keeps its charge between fires. The pulse limiter (AO3400 → 10 nF → AO3401) turns the switch off by letting its gate recharge, not by actively pulling it off. That slow tail is what holds a light load high. A heavier load shows separate pulses: one per trigger, 4.2–5.1 µs above 5 V into 260 Ω. These are resistive-load observations. A real heater (tens of ohms) should cut the tail shorter, but the pulse length and energy with a cartridge fitted haven't been measured. So they can't yet be checked against the 4–10 µs that the HP cartridge module write-up gives for these lines ([hackaday.io/project/176931](https://hackaday.io/project/176931-hp-printer-cartridge-control-module)). The firmware's 2.9 µs cap limits the F3/F5 triggers, not the PWRA/PWRB output.

`la_check.py` reports PWRA/PWRB as mismatches because it expects each fire pulse to be exactly the F3/F5 width (6 words). It should allow the limiter's stretch, or check F3/F5 at the header instead.

![Q3/Q4 drains](fet_drains.jpg)

## 4. Analyzer notes (DL16 Plus, FPGA v2.22)

- **"Immediate" captures only start when every connected input is LOW**, disabled channels included. A line that is HIGH throughout the event, like an unloaded PWRA/PWRB or a 3.3 V supply pin, stalls the capture until it falls. Keep such lines unplugged or loaded.
- Keep a jumper from **PWM0 to a spare channel** (CH8 here, 100 kHz during each capture) as a health check. Without it, a flat capture can't be trusted.
- The headless `atk-dl16` CLI ([ATK-Logic-Mcp](https://github.com/gjjisadog/ATK-Logic-Mcp) at 5fc4774) needed local fixes to be usable:
  - send Stop and drain before and after each capture, so a killed run no longer leaves the FPGA armed;
  - skip stale packets while reading the MCU version;
  - `--timeout` and `--pwm0 <hz>` options;
  - timeouts in the MCP server.

## 5. Comparison with the public references

The reference is Sprite_tm's [Magic Printer Cartridge Paintbrush](http://spritesmods.com/?art=magicbrush&page=3) and his working driver [printercart_simple](https://github.com/Spritetm/printercart_simple) (`printcart_buffer_filler.c`, `waveform_tpl_color_b`). The PolyDye daughter board is his `sch_cart` circuit.

| What | Reference | Ours (measured) | |
|---|---|---|---|
| Bus bit → signal (D1 D2 D3 CSYNC S2 S4 S1 S5 DCLK S3 F3 F5) | bits 0–11 | same | ✅ |
| Word clock | 3.333 MHz | 3.333 MHz nominal (3.25 measured) | ✅ |
| Packet | 27 template words + 8 idle = 10.5 µs, 14 packets | 10.5 µs, 14 packets | ✅ |
| DCLK | 4 pulses of 2 words, words 2/6/10/14 | same | ✅ |
| CSYNC | 3 words per packet, 5 pulses in the last | same | ✅ |
| S1–S5 | 2 words at words 3, 7, 11, 15, 20 | same (0.3, 1.5, 2.7, 3.9, 5.4 µs after DCLK) | ✅ |
| F3 / F5 | 6 words at words 12–17 / 21–26 | 1.78 µs at the same positions | ✅ |
| Data polarity | line HIGH = don't fire, LOW in a bit window = fire | same | ✅ |
| Fire pulse length | 4–10 µs | 4.2–5.1 µs above 5 V into 260 Ω; not measured with a cartridge | ❔ |
| S/DCLK and fire supply | **16 V** | **12.6 V** (J6, U2 pin 16) | ⚠️ |
| D/CSYNC supply | **9 V** | **7.6 V** (U1 pin 16) | ⚠️ |

Apart from the fire pulse into a real heater, which hasn't been measured, the only difference is the supply rails. The fire energy goes with V², so if the heater pulse follows the 1.8 µs trigger, it delivers about **62 %** at 12.6 V of what the reference does at 16 V. A trigger of about 2.9 µs would roughly make that up. At our clock the firmware now allows at most 9 words (2.7 µs) for live ink, because of its 2.9 µs cap. The earlier stripe tests at pulse 10 (3.0 µs) ran before that cap existed, and still gave no ink. That's only true if the rail holds up under load, though. The HP cartridge module project above found that its first boost converter "did not provide enough current to initiate ink firing". The 12.6 V figure was measured unloaded; nobody has looked at the rail while the cartridge fires.

## 6. Not verified yet (next steps)

1. **Interface board routing:** map each cable pin to its pogo pin and the cartridge pad it lands on (pogo pins numbered P1–P16 below), and compare with the HP 63 pad layout. Beep each pogo pin to the breakout, with the cable's daughter-board end in the breakout. The two ground pins show which way the numbering runs.
2. **Contact with the cartridge seated**, same setup, board off:
   - pin 9 ↔ pin 16 should go from open to a beep (the cartridge's ground pads are joined inside it);
   - one of pins 8/13 should show the TS resistance to ground;
   - each logic pin should read about 0.4–0.8 V to ground in diode mode.
3. **Stock firmware on the same wiring:** capture it once to confirm on the wire that our waveform matches stock. So far stock has only been compared by reading its code.
4. **Second cartridge:** the HP 63/65 merged cartridge (July 2026) should be electrically the same per HP, but it has never been run on a PolyDye.
5. **Boost rail under load:** watch the 16 V rail (AO3401 source or U2 pin 16) while the cartridge fires. A meter shows only the average, so use a divider into an analyzer channel or a scope. Then check what the PolyDye designer intended for J6: 12.6 V, or the reference 16 V.

![Pogo pins P1–P16](pogo_numbers.jpg)

## Files

| File | What |
|---|---|
| `fig1_column.png` | One column, all 10 logic lines at the cable end |
| `fig2_packets.png` | Two packets with F3/F5 triggers and PWRA/PWRB fire pulses (260 Ω) |
| `fig3_fire_stage.png` | Fire outputs with a 1 kΩ load (looks stuck) vs 260 Ω (14 pulses) |
| `fig4_u2_dclk.png` | U2 input vs output for DCLK |
| `la_check_logic.txt`, `channels_logic.yaml`, `capture_logic_cap_1795414811909_2883.csv` | Checker run, map and capture for section 2 |
| `fet_drains.jpg`, `pogo_numbers.jpg`, `breakout_pins.jpg` | Probe points: Q3/Q4 drains, pogo pin numbering, breakout pin numbering |
