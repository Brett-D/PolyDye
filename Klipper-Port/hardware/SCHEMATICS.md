# PolyDye schematics and interconnects

This is the full picture of the PolyDye boards and how they are wired in Brett's setup (Ender 3 V2, Sprite extruder, Klipper on a Raspberry Pi 3 running MainsailOS).

- **PDF:** [`PolyDye_Schematics.pdf`](PolyDye_Schematics.pdf), with a cover and index, the system interconnect sheet, every table below, and the main, daughter and interface board schematics.
- **KiCad projects (made with KiCad 10):**
  - [`system/`](system/): every board and cable in one sheet.
  - [`main/`](main/), [`daughter/`](daughter/), [`interface/`](interface/): one sheet per board.
- **Measurement notes:** the checklist IDs used here (A1, B4, C4 …) are the rows in [`README.md`](README.md) section 5.

Everything is generated, so the drawings and tables can't drift apart:
- `tools/polydye_hw.py` holds the facts.
- `tools/gen_schematics.py` writes the KiCad sheets.
- `tools/build_pdf.py` exports the PDFs and ERC reports and refreshes the tables in this file.

```
cd hardware
pip install -r tools/requirements.txt
python tools/build_pdf.py            # needs kicad-cli and Edge or Chrome
python tools/build_pdf.py --md-only  # only refresh the tables in this file
```

Edit the facts in `polydye_hw.py` or `gen_schematics.py`, never the tables or `.kicad_sch` files directly.

## How sure is each fact?

Every row says what it's based on:

<!-- BEGIN GENERATED: legend -->
| Tag | Meaning |
|---|---|
| ✅ &lt;id&gt; &lt;date&gt; | Measured by Brett. The ID is the checklist row in hardware/README.md section 5 |
| [FW] | Read from the stock firmware image (GPIO numbers, bus layout). Hardware facts only |
| [PHOTO] | Read from the board photos: silkscreen, part markings, which part sits next to which |
| [REF] | Assumed from Sprite_tm's Magic Brush reference design (the daughter board reuses its designators) |
| [SETUP] | How Brett's printer is wired |
| TBD | Not known yet. Each TBD has a row in the open-items checklist |
<!-- END GENERATED: legend -->

---

## 1. System overview

```mermaid
flowchart LR
  PSU["5.1 V USB-C supply"] -- "W1 power" --> J4
  PI["Raspberry Pi 3<br/>MainsailOS + Klipper"] -- "W2 USB: Klipper link + data port" --> J7
  PI -- "W3 USB" --> PRN["Ender 3 V2 mainboard<br/>STM32F103 + CH340"]
  FT["FT232RL, 3.3 V<br/>(optional)"] -. "W4 UART + auto-reset" .-> J1
  subgraph MAIN["Main board v1.19, ESP32-S3-WROOM-1-N8R8"]
    J4["J4 USB-C power"]
    J7["J7 USB-C native USB"]
    J1["J1 prog / UART"]
    J5["J5 2x7"]
    J6["J6 JST, rails"]
  end
  J5 -- "W5 14-way ribbon" --> DH
  J6 -- "W6 3-wire power lead" --> DJ
  subgraph DAU["Daughter board: 2x CD4504, 2 pulse limiters"]
    DH["2x7 header"]
    DJ["3-pin JST"]
    DF["J1 16-way FPC"]
  end
  DF -- "W7 16-way FFC" --> IF["Interface board<br/>FPC + 16 pogo pins"]
  IF -- "W8 pogo pins on pads" --> CART["HP 63 / 302 / 123 / 803<br/>cartridge"]
```

- **The Pi is in charge.** Klipper drives the printer's own MCU over W3. It also drives the PolyDye main board as a second MCU (`[mcu polydye]`) over W2, so ink passes are timed on Klipper's clock.
- **J4 is the main board's only power input.** With this firmware, J7's VBUS shows no path to the board's 5 V rail (B5), so the Pi's USB port doesn't power it. A GPIO-switched path isn't ruled out, and the stock firmware (which ran J7 as a USB host) wasn't tested this way. With the board running and J7 unplugged, J7 VBUS shows about 2.5 V from a ~1 kΩ source: probably the ESP32's D+ pull-up leaking through the protection IC (U93) next to J7 (unverified).
- **Ink path:** the main board puts 3.3 V logic on the J5 ribbon, and the daughter board shifts it up to the two rails from J6. The interface board then carries the result to the cartridge pads.
- **The FT232 is only for the console and flashing.** Don't leave it plugged into an unpowered board: it back-powers the ESP32 through RXD0 and the chip ends up in a brownout loop.

### Cables

<!-- BEGIN GENERATED: cables -->
| ID | From | To | Cable | Conductors | Length | Notes | Basis |
|---|---|---|---|---|---|---|---|
| W1 | 5.1 V USB-C supply (Raspberry Pi type) | Main J4 (USB-C) | USB-C cable | VBUS, GND (CC) | n/a | The board's only power input. Powers the ESP32-S3, the 3V3 regulator and both boost converters | ✅ in use |
| W2 | Raspberry Pi 3 USB-A port | Main J7 (USB-C) | USB-A to USB-C cable | D+, D-, GND, VBUS | n/a | Klipper link: the board is a second Klipper MCU ([mcu polydye], CDC port if00) plus the pass data port (if02), VID:PID 303A:4002. With this firmware J7 VBUS shows no path to the board's 5 V (B5; a GPIO-switched path isn't ruled out, and the stock USB-host firmware wasn't tested), so the Pi doesn't power the board | ✅ B5 2026-11-16 |
| W3 | Raspberry Pi 3 USB-A port | Ender 3 V2 mainboard USB | USB cable | D+, D-, GND, VBUS | n/a | Klipper's main MCU (STM32F103 behind a CH340 USB-serial chip) | [SETUP] |
| W4 | FT232RL breakout, jumper on 3.3 V (optional) | Main J1 (5-pin header) | 5 jumper wires + 2 x 1 kohm | TXD, RXD, GND, DTR, RTS | n/a | TXD to J1.2, RXD to J1.3, GND to J1.5, DTR via 1 kohm to J1.4 (IO0), RTS via 1 kohm to J1.1 (EN), VCC not connected. esptool auto-reset works. Unplug it when J4 is off: it back-powers the board through RXD0 (brownout loop) | ✅ in use; back-powering seen 2026-11-16 |
| W5 | Main J5 (2x7, 2.54 mm) | Daughter 2x7 header | 14-way ribbon, 2x7 IDC sockets, straight | +3V3, GND, D1-D3, CSYNC, S1-S5, DCLK, F3, F5 | Brett's is 300 mm | Run on the PR #5 mount: about 243 mm at X min, 123 mm at X max. Signals are 3.3 V logic; the daughter board shifts them up | J5 side ✅ A1-A6; straight cable [PHOTO] |
| W6 | Main J6 (3-pin JST) | Daughter 3-pin JST | 3-wire JST lead, 'inverted' (ends not pin-for-pin) | J6.1 high rail 12.6 V, J6.2 low rail 7.6 V, J6.3 GND | same run as W5 | Feeds the CD4504 VDD pins and the nozzle pulse limiters. Daughter-side pin numbers not traced | ✅ B4, C4; daughter pins TBD (C6) |
| W7 | Daughter J1 (16-way FPC) | Interface board FPC (16-way) | 16-way flat flex cable | 12 cartridge signals, GND, unknown | short (inside the holder) | Pin-to-pin correspondence (pin 1 to pin 1, or reversed) not checked | 16-way [PHOTO]; orientation TBD (D2) |
| W8 | Interface board pogo pins (16) | Cartridge contact pads (16) | spring pins pressing on the pads | 16 | n/a | The holder presses the pogo field onto the cartridge's contact pads | [PHOTO] 16 pins; which pin hits which pad TBD (D1, D3) |
<!-- END GENERATED: cables -->

## 2. Power

```mermaid
flowchart LR
  PSU["5.1 V supply, J4"] --> V5["+5V_IN"]
  V5 --> U6["U6, SOT-223 regulator"] --> V3["+3V3: ESP32-S3, microSD,<br/>CD4504 VCC via J5.1"]
  V5 --> B1["Boost #1<br/>(hypothesis)"] --> HI["'+16V' rail, 12.6 V: J6.1<br/>daughter U2 VDD, pulse limiters"]
  V5 --> B2["Boost #2, U2<br/>(hypothesis)"] --> LO["'+9V' rail, 7.6 V: J6.2<br/>daughter U1 VDD"]
  IO1["ESP32 IO1 HIGH"] -. enable .-> B1
  IO1 -. enable .-> B2
```

<!-- BEGIN GENERATED: power -->
| Rail (net) | Source | Switched by | Measured | Feeds | Basis |
|---|---|---|---|---|---|
| +5V_IN | J4 VBUS from a 5.1 V USB-C supply | always on | 5.1 V (supply) | U6 (3V3 regulator), both boost converters | ✅ in use |
| +3V3 | U6, SOT-223 marked 'TJ 25', assumed LDO | always on | 3.3 V on J5.1 (B1) | ESP32-S3 module, microSD, both CD4504 VCC pins (pin 1) through J5.1 | ✅ B1; U6 role [PHOTO] |
| +16V (high rail) | Boost converter: IC + 10 uH inductor + Schottky. Hypothesis: the top one (D1, R3/R7) | IO1 HIGH | 12.6 V unloaded (B4); about 5 V when off (B3) | J6.1 to daughter U2 VDD (S1-S5, DCLK) and the two pulse limiters (PWRA / PWRB) | ✅ B3, B4, C4; which IC TBD (A16) |
| +9V (low rail) | Boost converter: U2 + 10 uH inductor + D2 (hypothesis) | IO1 HIGH | 7.6 V unloaded (B4); about 5 V when off (B3) | J6.2 to daughter U1 VDD (D1-D3, CSYNC) | ✅ B3, B4, C4; which IC TBD (A16) |
| J7_VBUS | The Pi's 5 V through the W2 cable | n/a | With J4 on, this firmware running and the Pi unplugged: about 2.5 V open-circuit, 1.3 V into 1 kohm, so a ~1 kohm source (B5) | No path to +5V_IN seen with this firmware (B5); a GPIO-switched path isn't ruled out and the stock firmware wasn't tested. Probably only U93's VBUS pin, back-fed from the D+ pull-up; U93 identity unverified (A14) | ✅ B5 2026-11-16 |

The rail names '+16V' and '+9V' come from the reference design. PolyDye runs them at about 12.6 V and 7.6 V.

Hypothesis for which boost makes which rail [PHOTO]: R3 is marked 124 (120 kohm) and R7 12C (13.0 kohm) next to the top boost; next to U2 a resistor reads 583 or 683 and another 12C. As feedback dividers with a 1.23 V reference they give 1.23 x (1 + 120/13) = 12.6 V and 1.23 x (1 + 68/13) = 7.7 V, which matches B4. Not verified: check A16.

With the boosts off, the 5 V input passes through each inductor and diode, so J6 reads about 5 V (B3).

Sprite_tm measured the high rail needing bursts of 400 mA or more while firing; the low rail only a few mA [REF].
<!-- END GENERATED: power -->

## 3. Cartridge signal chain

Each cartridge line, from the ESP32-S3 pin to the cartridge pad. On the main board the cartridge bus is the ESP32-S3 LCD_CAM peripheral in i80 16-bit mode.

| Part of the chain | Status |
|---|---|
| GPIO to J5 | Measured (A1–A6) |
| Daughter-board stage | From the reference design |
| FPC and pogo pin numbers | Not traced yet: open items C5, D1, D2 and D3 fill them in |

<!-- BEGIN GENERATED: chain -->
| Bus bit | Signal | GPIO (pad) | J5 = header pin | Daughter stage | In -> out pin | High level | Cartridge pad | Daughter FPC pin | Pogo pin | Basis |
|---|---|---|---|---|---|---|---|---|---|---|
| 0 | D1 | IO10 (18) | 8 | U1 CD4504, channel B | 5 -&gt; 4 | 7.6 V | D1 | TBD | TBD | GPIO and J5 ✅ A1-A5; bit [FW]; channel [REF] (C1/C2) |
| 1 | D2 | IO18 (11) | 4 | U1 channel C | 7 -&gt; 6 | 7.6 V | D2 | TBD | TBD | GPIO and J5 ✅ A1-A5; bit [FW]; channel [REF] (C1/C2) |
| 2 | D3 | IO8 (12) | 2 | U1 channel E | 11 -&gt; 12 | 7.6 V | D3 | TBD | TBD | GPIO and J5 ✅ A1-A5; bit [FW]; channel [REF] (C1/C2) |
| 3 | CSYNC | IO9 (17) | 6 | U1 channel D | 9 -&gt; 10 | 7.6 V | CSYNC | TBD | TBD | GPIO and J5 ✅ A1-A5; bit [FW]; channel [REF] (C1/C2) |
| 4 | S2 | IO11 (19) | 10 | U2 CD4504, channel D | 9 -&gt; 10 | 12.6 V | S2 | TBD | TBD | GPIO and J5 ✅ A1-A5; bit [FW]; channel [REF] (C1/C2) |
| 5 | S4 | IO47 (24) | 9 | U2 channel C | 7 -&gt; 6 | 12.6 V | S4 | TBD | TBD | GPIO and J5 ✅ A1-A5; bit [FW]; channel [REF] (C1/C2) |
| 6 | S1 | IO21 (23) | 11 | U2 channel B | 5 -&gt; 4 | 12.6 V | S1 | TBD | TBD | GPIO and J5 ✅ A1-A5; bit [FW]; channel [REF] (C1/C2) |
| 7 | S5 | IO14 (22) | 13 | U2 channel A | 3 -&gt; 2 | 12.6 V | S5 | TBD | TBD | GPIO and J5 ✅ A1-A5; bit [FW]; channel [REF] (C1/C2) |
| 8 | DCLK | IO13 (21) | 14 | U2 channel F | 14 -&gt; 15 | 12.6 V | DCLK | TBD | TBD | GPIO and J5 ✅ A1-A5; bit [FW]; channel [REF] (C1/C2) |
| 9 | S3 | IO12 (20) | 12 | U2 channel E | 11 -&gt; 12 | 12.6 V | S3 | TBD | TBD | GPIO and J5 ✅ A1-A5; bit [FW]; channel [REF] (C1/C2) |
| 10 | F3 (fire A) | IO48 (25) | 7 | Pulse limiter A: Q5 AO3400, C27, Q3 AO3401 | Q5 gate -&gt; Q3 drain | 12.6 V pulse via R30 2.7 ohm | PWRA | TBD | TBD | GPIO and J5 ✅ A3/A5; bit [FW]; stage [REF] (C3) |
| 11 | F5 (fire B) | IO17 (10) | 5 | Pulse limiter B: Q6 AO3400, C28, Q4 AO3401 | Q6 gate -&gt; Q4 drain | 12.6 V pulse via R31 2.7 ohm | PWRB | TBD | TBD | GPIO and J5 ✅ A3/A5; bit [FW]; stage [REF] (C3) |
| - | +3V3 | module pad 2 | 1 | U1, U2 pin 1 (VCC) | - | 3.3 V | - | - | - | J5 ✅ A6, B1; CD4504 pin [REF] |
| - | GND | module pad 1 | 3 | U1, U2 pins 8, 13 (VSS, MODE) | - | 0 V | GND (two pads) | TBD | TBD | J5 ✅ A6; CD4504 pins [REF] |
| - | TS, ID | - | - | not used by the reference design | - | - | TS, ID | TBD | TBD | [REF] |

J5 and the daughter header share pin numbers because the ribbon is straight (W5).

The bus is the ESP32-S3 LCD_CAM peripheral in i80 16-bit mode, so bit n is LCD data line n [FW].

F3 / F5 heat the nozzles. They must stay LOW from reset; any bench work is with the cartridge removed.
<!-- END GENERATED: chain -->

## 4. The boards

### Main board v1.19 ([schematic](main/PolyDye_Main.pdf))

- **ESP32-S3-WROOM-1-N8R8:** every GPIO the stock firmware uses, with the functions measured on the bench.
- **Connectors:** J1 (programming / UART), J4 (USB-C power), J5 (ribbon), J6 (rails), J7 (native USB) and the microSD socket.
- **Power:**
  - U6 3.3 V regulator.
  - Two boost converters, each drawn as IC + 10 µH inductor + diode + feedback divider. The topology and values come from the photos; the wiring is assumed.
  - IO1 enables both (B4).
- **USB-C CC resistors:** 5.1 kΩ on J4 and J7. These are pull-downs, so both ports act as a sink / device.
- **U93, the 6-pin IC beside J7:** drawn as a USB protection IC on D+ / D− with its VBUS pin on J7 VBUS. Only its position and the B5 reading support this; its identity is unverified (A14).
- **LEDs:**
  - D6 and D8 are on IO38 and IO40 (A8).
  - D3, D4, D5 and D7 are drawn with their resistors, but what drives them is TBD (A13).
- **Tact switch:** it is neither EN nor IO0 (A10). Its GPIO is probably one of the module pads the firmware never uses: IO2, IO3, IO41, IO42, IO45 or IO46 (A15).
- **Parts not drawn:** parts seen on the board whose wiring isn't traced are listed in a text block on the sheet and in the parts table below.

**Boost hypothesis** (from the photos, check A16). The resistors next to each boost are marked:
- Top boost: R3 = `124` (120 kΩ) and R7 = `12C` (13.0 kΩ).
- U2: `583` or `683`, and `12C` (13.0 kΩ).

If they are the feedback dividers of a boost IC with a 1.23 V reference:
- 1.23 × (1 + 120/13) = 12.6 V
- 1.23 × (1 + 68/13) = 7.7 V

Both match the measured rails (B4). That would make the top boost the high ("+16V") rail and U2 the low ("+9V") rail.

### Daughter board ([schematic](daughter/PolyDye_Daughter.pdf))

This board follows Sprite_tm's Magic Brush cartridge driver, and the silk designators match.
- **U1, the low-rail CD4504, is next to the header.** It shifts D1–D3 and CSYNC to 7.6 V.
- **U2, the high-rail CD4504, is next to the JST.** It shifts S1–S5 and DCLK to 12.6 V.
- **F3 and F5 each drive a pulse limiter** (AO3400, then a 10 nF coupling cap, then AO3401) that sources PWRA / PWRB from the high rail through 2.7 Ω. The coupling cap ends a fire pulse even if the GPIO sticks high. Don't rely on that.
- **The rails reaching U1 and U2 are measured (C4).** The CD4504 channel assignment, the JST pin order and the FPC pin numbers are still TBD (C1, C2, C6, C5).

### Interface board ([schematic](interface/PolyDye_Interface.pdf))

A passive board:
- One end has a 16-way FPC connector, and 16 traces run to 16 pogo pins.
- The pogo pins sit in a cluster of 9 and a cluster of 7, matching the cartridge's 9-pad and 7-pad sides (mirrored, because the pins face the pads).
- Legible silk labels: J4, J21, J26, J27, J28, J31 and J33. The other nine labels are hidden by the pins.

The traces dive under the pins and through vias, so the FPC-to-pogo map can't be read from the photo (D1). The sheet numbers each pogo by the FPC pin it connects to.

### Connector pinouts

<!-- BEGIN GENERATED: pinouts -->
| Board | Connector | Pin | Signal / net | Goes to | Basis |
|---|---|---|---|---|---|
| Main | J1 (5-pin header, prog/UART) | 1 | EN | module pad 3 (reset) | ✅ A11 |
| Main | J1 | 2 | RXD0 | module pad 36 | ✅ A11 |
| Main | J1 | 3 | TXD0 | module pad 37 | ✅ A11 |
| Main | J1 | 4 | IO0 (boot strap) | module pad 27 | ✅ A11 |
| Main | J1 | 5 | GND | GND | ✅ A11 |
| Main | J4 (USB-C, power) | VBUS | +5V_IN | U6, both boosts | ✅ in use |
| Main | J4 | CC1 / CC2 | J4_CC1 / J4_CC2 | R23 / R24, 5.1 kohm (marked 512) to GND, assumed | [PHOTO] |
| Main | J4 | D+ / D- | not traced | probably unused (power-only port) | TBD |
| Main | J4 | GND | GND |  | ✅ in use |
| Main | J5 (2x7, ribbon) | 1-14 | see the signal chain table | daughter header, same pin | ✅ A1-A6 |
| Main | J6 (3-pin JST) | 1 | +16V rail (12.6 V) | daughter U2 VDD, pulse limiters | ✅ B4, C4 |
| Main | J6 | 2 | +9V rail (7.6 V) | daughter U1 VDD | ✅ B4, C4 |
| Main | J6 | 3 | GND |  | ✅ B3 |
| Main | J7 (USB-C, native USB) | D+ / D- | USB_DP / USB_DN | IO20 (pad 14) / IO19 (pad 13) | ✅ functionally (enumerates as a USB device); A12 beep not done |
| Main | J7 | VBUS | J7_VBUS | U93 VBUS pin (assumed); no 5 V path seen with this firmware, GPIO switch not ruled out | ✅ B5 2026-11-16 (this firmware); U93 [PHOTO] |
| Main | J7 | CC1 / CC2 | J7_CC1 / J7_CC2 | R5 / R6, 5.1 kohm (marked 512) to GND, assumed | [PHOTO] |
| Main | J7 | GND | GND |  | ✅ in use |
| Main | microSD socket | CLK, CMD | SD_CLK, SD_CMD | IO15, IO16 | ✅ card mounts (4-bit) |
| Main | microSD socket | DAT0-DAT3 | SD_D0-SD_D3 | IO6, IO7, IO4, IO5 | ✅ card mounts (4-bit) |
| Main | microSD socket | card detect | SD_CD | IO39, active-low (0 = card in) | ✅ A9 |
| Main | Tact switch | 2 legs | unknown GPIO | not EN, not IO0 (A10) | TBD (A15) |
| Daughter | 2x7 header | 1-14 | same as main J5 | CD4504 inputs and AO3400 gates | [REF] (C1-C3) |
| Daughter | 3-pin JST | ? | +16V rail | U2 pin 16, pulse limiters | ✅ C4 (rail); pin TBD (C6) |
| Daughter | 3-pin JST | ? | +9V rail | U1 pin 16 | ✅ C4 (rail); pin TBD (C6) |
| Daughter | 3-pin JST | ? | GND |  | pin TBD (C6) |
| Daughter | J1 (16-way FPC) | ? | HV_D1-D3, HV_CSYNC, HV_S1-S5, HV_DCLK, HV_PWRA/B, GND | interface board over W7 | 16-way [PHOTO]; pins TBD (C5) |
| Interface | FPC (16-way) | 1-16 | one trace per pin | one pogo pin each (16 traces seen) | [PHOTO] |
| Interface | 16 pogo pins | 2 clusters: 9 + 7 | one per cartridge pad | legible silk: J4, J21, J26, J27, J28, J31, J33 | [PHOTO]; map TBD (D1) |
<!-- END GENERATED: pinouts -->

### Parts

<!-- BEGIN GENERATED: parts -->
| Board | Ref | Part / marking | Function | Basis |
|---|---|---|---|---|
| Main | (module) | ESP32-S3-WROOM-1-N8R8, marked MCN8R8 | 8 MB flash, 8 MB octal PSRAM (uses IO35-37) | ✅ (esptool) |
| Main | U6 | SOT-223, marked 'TJ 25' | 3.3 V regulator from +5V_IN (assumed LDO); TP3 next to it | [PHOTO]; 3.3 V ✅ B1 |
| Main | (top boost IC) | small SOT-23 style IC, designator not legible | Boost converter for one rail | [PHOTO] |
| Main | U2 | small SOT-23 style IC | Boost converter for the other rail | [PHOTO] |
| Main | (2 inductors) | marked 100 (10 uH), designators hidden under the parts | Boost inductors | [PHOTO] |
| Main | D1, D2 | SMA/SOD-123F style diodes | Boost output diodes (assumed Schottky) | [PHOTO] |
| Main | R3, R7 | 124 (120 kohm), 12C (13.0 kohm) | Feedback divider of the top boost? (gives 12.6 V) | [PHOTO], hypothesis |
| Main | R13, R14 | 583 or 683, 12C (13.0 kohm) | Feedback divider of U2? (68 kohm gives 7.7 V) | [PHOTO], hypothesis |
| Main | R1, R2, R15, R16 | R15, R16 marked 0 (0 ohm) | Around the boosts; function TBD | [PHOTO] |
| Main | C1, C3, C5, C6, C7 | ceramic | Boost input / output capacitors (assumed) | [PHOTO] |
| Main | C9, C10, C11, C16 | ceramic | U6 input / output capacitors (assumed) | [PHOTO] |
| Main | R23, R24 | 512 (5.1 kohm) | J4 CC pull-downs (USB-C sink), assumed | [PHOTO] |
| Main | R5, R6 | 512 (5.1 kohm) | J7 CC pull-downs (USB-C device), assumed | [PHOTO] |
| Main | U93 (6-pin IC by J7) | SOT-23-6, marking not read | Probably a USB ESD array on D+/D- with its VBUS pin on J7 VBUS (fits the B5 reading) | [PHOTO]; TBD (A14) |
| Main | R8-R12 | 01C (10 kohm) x 5 | Next to the SD socket: CMD and DAT0-3 pull-ups (assumed) | [PHOTO] |
| Main | C8, C12, C14, C15 | ceramic | Module and SD decoupling (assumed) | [PHOTO] |
| Main | D6 + R20 | LED, 331 (330 ohm) | IO38 LED, active-high | ✅ A8; R20 by adjacency |
| Main | D8 + R22 | LED, 331 (330 ohm) | IO40 LED, active-high | ✅ A8; R22 by adjacency |
| Main | D7 + R25 | LED, 01A (100 ohm) | Function TBD | [PHOTO]; TBD (A13) |
| Main | D3 + R17 | LED, 331 (330 ohm), next to J4 | Function TBD (power LED?) | [PHOTO]; TBD (A13) |
| Main | D4 + R18, D5 + R19 | LEDs next to J6; R18 01B (1 kohm) | Function TBD (rail LEDs?) | [PHOTO]; TBD (A13) |
| Main | Tact switch + R21 | 6 mm switch; R21 01C (10 kohm) | User button on an unknown GPIO; R21 pull-up? | ✅ A10 (not EN/IO0); GPIO TBD |
| Main | R4, C4, C13 | R4 01C (10 kohm) | Near J1 and J4; EN pull-up / RC? TBD | [PHOTO] |
| Main | R27 | 0 (0 ohm) | Near U6; link | [PHOTO] |
| Main | TP1, TP3 | test pads | TP1 by the top boost, TP3 by U6 (B2 not measured) | [PHOTO] |
| Main | H3, H4 | mounting holes |  | [PHOTO] |
| Daughter | U1 | TI CD4504BM (SOIC-16) | Level shifter to the low rail: D1-D3, CSYNC | ✅ C4 (rail); channels [REF] |
| Daughter | U2 | TI CD4504BM (SOIC-16) | Level shifter to the high rail: S1-S5, DCLK | ✅ C4 (rail); channels [REF] |
| Daughter | Q5, Q6 | AO3400 (N-MOSFET) | Pulse limiter inputs (F3, F5), 10 kohm gate pull-downs R22, R23 | [REF] + [PHOTO] |
| Daughter | Q3, Q4 | AO3401 (P-MOSFET) | Pulse limiter outputs PWRA, PWRB | [REF] + [PHOTO] |
| Daughter | R30, R31 | 2.7 ohm | Series resistors from the high rail into the pulse limiters | [REF] |
| Daughter | R18-R21 | 1 kohm | Pulse limiter bias | [REF] |
| Daughter | C27, C28 | 10 nF | Coupling caps: end each fire pulse even if F3/F5 stick high | [REF] |
| Daughter | C29-C33 | 100 nF / 10 nF | Rail decoupling and PWRA filter | [REF] |
| Daughter | J1 | 16-way FPC connector | To the interface board | [PHOTO] |
| Interface | FPC | 16-way FPC connector (designator not legible) | From the daughter board | [PHOTO] |
| Interface | J4, J21, J26, J27, J28, J31, J33 + 9 more | pogo pins | Press on the 16 cartridge pads | [PHOTO] |
<!-- END GENERATED: parts -->

## 5. Open items

These fill in every TBD above. Each row says which table it completes. When one is done:
1. Update `tools/polydye_hw.py` (and `tools/gen_schematics.py` if a net changes).
2. Run `python tools/build_pdf.py`.
3. Record the result in [`README.md`](README.md) section 5.

<!-- BEGIN GENERATED: open -->
| ID | What | How | Fills in |
|---|---|---|---|
| C5 | Daughter FPC pin numbers | Power off, FFC unplugged. Number the FPC pins 1-16 from the end marked on the connector or silk; if neither end is marked, pin 1 is the left end with the component side up and the opening facing you. Note which rule you used. Beep each CD4504 output (U1 pins 4, 6, 10, 12; U2 pins 2, 4, 6, 10, 12, 15), each AO3401 drain and GND (header pin 3) to the 16 J1 pins. Note any pin that beeps to nothing | Signal chain: daughter FPC pin |
| D2 | FFC pin correspondence (W7) | Fit the FFC between daughter J1 and the interface board's FPC as in use, both numbered as in C5 / D1. Beep daughter J1 pin 1 to the interface FPC pins: it lands on pin 1 (straight) or pin 16 (reversed). Check pin 16 the same way | Cables: W7 |
| D1 | Interface FPC to pogo map | Interface board on its own. Number the FPC pins 1-16 from the end marked on the connector or silk; if neither end is marked, pin 1 is the left end with the component side up and the opening facing you. Note which rule you used. Beep each FPC pin to the pogo tips and note the pogo's silk label, or its cluster (9 or 7) and position counted from the FPC end | Signal chain: pogo pin |
| D3 | Pads, TS and ID | Name each pogo after the pad it lands on, from Sprite_tm's pad photo (README section 4). The pogo field is mirrored: the 9-pin cluster sits on the 9-pad side. TS is on the 7-pad side and ID on the 9-pad side, so the spare pogo in the 7-pin cluster is TS and the one in the 9-pin cluster is ID. Cross-check with everything fitted: beep a few CD4504 outputs straight to their pogo tips | Signal chain: cartridge pad; TS / ID |
| C1, C2 | CD4504 channels | Power off. Ribbon plugged into both boards. Beep main J5 pins 8, 4, 2, 6 to U1 pins 5, 7, 11, 9, and J5 pins 13, 11, 9, 10, 12, 14 to U2 pins 3, 5, 7, 9, 11, 14. This checks the ribbon too | Signal chain: daughter stage |
| C3 | Fire inputs | Power off. Beep J5.7 to the gate of one AO3400 and J5.5 to the other; each gate should also show about 10 kohm to GND | Signal chain: pulse limiters |
| C6 | Daughter JST pin order | Power off, J6 lead unplugged. Beep each daughter JST pin to U2 pin 16 (high rail), U1 pin 16 (low rail) and U1 pin 8 (GND). Pin 1 is the square pad | Pinouts: daughter JST |
| A16 | Which boost makes which rail | Power off. Beep the striped (cathode) end of D1 and of D2 to J6.1 and J6.2. Then read the inductor-side resistors: does R3 or R13 go to the diode cathode, and do R7 / R14 go to GND? | Power rails; boost hypothesis |
| A15 | Button GPIO | Power off. Beep each leg of the tact switch to module pads 15 (IO3), 16 (IO46), 26 (IO45), 34 (IO41), 35 (IO42), 38 (IO2) and to GND (pad 1) and 3V3 (pad 2). Also check R21 (10 kohm) from the GPIO leg to 3V3 | Pinouts: tact switch |
| A13 | LEDs D3, D4, D5, D7 | Power off: beep the far end of R17, R18, R19, R25 to +5V_IN (J4 VBUS), J6.1, J6.2, 3V3 and the unknown module pads above. Or power on from J4 only and note which LEDs light, then again with `boost on` | Parts: LED functions |
| A12 | J7 data lines | Power off. Beep J7 D+ / D- (A6/B6, A7/B7) to module pads 14 / 13. USB already works, so this only confirms the ESD chip passes them straight | Pinouts: J7 |
| A14 | Parts by J7 and J4 | Read U93 (the 6-pin IC by J7) and U6 with a magnifier; beep U93 to J7 D+, D-, VBUS and GND, and R5 / R6 / R23 / R24 to the CC pins | Parts: USB |
| B2 | Test points | J4 power only, stock firmware or `boost on`: measure TP1 and TP3 to GND | Parts: TP1, TP3 |

Safety: cartridge removed, J4 unplugged unless the row says otherwise. Use a meter, never a jumper wire, on the 12.6 V side. Brett does all probing.
<!-- END GENERATED: open -->

## ERC

`kicad-cli sch erc` leaves only intentional items:

| Sheet | Items | What they are |
|---|---|---|
| Main | 15 | 9 module pins whose wiring is unknown (IO2, IO3, IO35–37, IO41, IO42, IO45, IO46). 6 single-pin labels for connections not traced yet: the two switch legs, and the drive of LEDs D3, D4, D5 and D7 |
| Daughter | 3 | The untraced JST pins |
| Interface | 0 | |
| System | 0 | |
