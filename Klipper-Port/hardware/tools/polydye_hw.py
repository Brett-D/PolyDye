"""PolyDye hardware facts shared by the schematic generator and the PDF / Markdown write-up.

Every row carries a basis so confidence stays visible:
  OK <id> <date>  measured by Brett (checklist ID from hardware/README.md section 5)
  [FW]            read from the stock firmware.bin disassembly (hardware facts only)
  [PHOTO]         traced or read from the board photos (silk, markings, adjacency)
  [REF]           assumed from Sprite_tm's Magic Brush reference design
  [SETUP]         how Brett's printer is wired
  TBD             not known yet; see OPEN_ITEMS
"""

REV = "RE draft 2"
DATE = "2026-11-16"

# Main J5 / daughter header pin -> net name used in all schematics.
RIBBON = {
    "1": "+3V3", "3": "GND", "5": "CART_F5", "7": "CART_F3", "9": "CART_S4", "11": "CART_S1", "13": "CART_S5",
    "2": "CART_D3", "4": "CART_D2", "6": "CART_CSYNC", "8": "CART_D1", "10": "CART_S2", "12": "CART_S3",
    "14": "CART_DCLK",
}

# HP 63/302/123/803 contacts as named in Sprite_tm's photo (contact side). Side L has 7, side R has 9.
CONTACTS = [("S3", "L"), ("DCLK", "L"), ("D1", "L"), ("TS", "L"), ("D2", "L"), ("GND", "L"), ("PWRA", "L"),
            ("PWRB", "R"), ("S5", "R"), ("D3", "R"), ("CSYNC", "R"), ("S1", "R"), ("S4", "R"), ("S2", "R"),
            ("GND", "R"), ("ID", "R")]

LEGEND = [
    ("OK <id> <date>", "Measured by Brett. The ID is the checklist row in hardware/README.md section 5"),
    ("[FW]", "Read from the stock firmware image (GPIO numbers, bus layout). Hardware facts only"),
    ("[PHOTO]", "Read from the board photos: silkscreen, part markings, which part sits next to which"),
    ("[REF]", "Assumed from Sprite_tm's Magic Brush reference design (the daughter board reuses its designators)"),
    ("[SETUP]", "How Brett's printer is wired"),
    ("TBD", "Not known yet. Each TBD has a row in the open-items checklist"),
]

# ------------------------------------------------------------------------------------------------------------
# Cables between boards (system interconnect).
CABLES_COLS = ["ID", "From", "To", "Cable", "Conductors", "Length", "Notes", "Basis"]
CABLES = [
    ["W1", "5.1 V USB-C supply (Raspberry Pi type)", "Main J4 (USB-C)", "USB-C cable", "VBUS, GND (CC)",
     "n/a", "The board's only power input. Powers the ESP32-S3, the 3V3 regulator and both boost converters",
     "OK in use"],
    ["W2", "Raspberry Pi 3 USB-A port", "Main J7 (USB-C)", "USB-A to USB-C cable", "D+, D-, GND, VBUS",
     "n/a", "Klipper link: the board is a second Klipper MCU ([mcu polydye], CDC port if00) plus the pass data "
            "port (if02), VID:PID 303A:4002. With this firmware J7 VBUS shows no path to the board's 5 V (B5; a "
            "GPIO-switched path isn't ruled out, and the stock USB-host firmware wasn't tested), so the Pi doesn't power "
            "the board",
     "OK B5 2026-11-16"],
    ["W3", "Raspberry Pi 3 USB-A port", "Ender 3 V2 mainboard USB", "USB cable", "D+, D-, GND, VBUS", "n/a",
     "Klipper's main MCU (STM32F103 behind a CH340 USB-serial chip)", "[SETUP]"],
    ["W4", "FT232RL breakout, jumper on 3.3 V (optional)", "Main J1 (5-pin header)", "5 jumper wires + 2 x 1 kohm",
     "TXD, RXD, GND, DTR, RTS",
     "n/a", "TXD to J1.2, RXD to J1.3, GND to J1.5, DTR via 1 kohm to J1.4 (IO0), RTS via 1 kohm to J1.1 (EN), "
            "VCC not connected. esptool auto-reset works. Unplug it when J4 is off: it back-powers the board "
            "through RXD0 (brownout loop)", "OK in use; back-powering seen 2026-11-16"],
    ["W5", "Main J5 (2x7, 2.54 mm)", "Daughter 2x7 header", "14-way ribbon, 2x7 IDC sockets, straight",
     "+3V3, GND, D1-D3, CSYNC, S1-S5, DCLK, F3, F5", "Brett's is 300 mm",
     "Run on the PR #5 mount: about 243 mm at X min, 123 mm at X max. Signals are 3.3 V logic; the daughter "
     "board shifts them up", "J5 side OK A1-A6; straight cable [PHOTO]"],
    ["W6", "Main J6 (3-pin JST)", "Daughter 3-pin JST", "3-wire JST lead, 'inverted' (ends not pin-for-pin)",
     "J6.1 high rail 12.6 V, J6.2 low rail 7.6 V, J6.3 GND", "same run as W5",
     "Feeds the CD4504 VDD pins and the nozzle pulse limiters. Daughter-side pin numbers not traced",
     "OK B4, C4; daughter pins TBD (C6)"],
    ["W7", "Daughter J1 (16-way FPC)", "Interface board FPC (16-way)", "16-way flat flex cable",
     "12 cartridge signals, GND, unknown", "short (inside the holder)",
     "Pin-to-pin correspondence (pin 1 to pin 1, or reversed) not checked",
     "16-way [PHOTO]; orientation TBD (D2)"],
    ["W8", "Interface board pogo pins (16)", "Cartridge contact pads (16)", "spring pins pressing on the pads",
     "16", "n/a", "The holder presses the pogo field onto the cartridge's contact pads",
     "[PHOTO] 16 pins; which pin hits which pad TBD (D1, D3)"],
]

# ------------------------------------------------------------------------------------------------------------
POWER_COLS = ["Rail (net)", "Source", "Switched by", "Measured", "Feeds", "Basis"]
POWER = [
    ["+5V_IN", "J4 VBUS from a 5.1 V USB-C supply", "always on", "5.1 V (supply)",
     "U6 (3V3 regulator), both boost converters", "OK in use"],
    ["+3V3", "U6, SOT-223 marked 'TJ 25', assumed LDO", "always on", "3.3 V on J5.1 (B1)",
     "ESP32-S3 module, microSD, both CD4504 VCC pins (pin 1) through J5.1", "OK B1; U6 role [PHOTO]"],
    ["+16V (high rail)", "Boost converter: IC + 10 uH inductor + Schottky. Hypothesis: the top one (D1, R3/R7)",
     "IO1 HIGH", "12.6 V unloaded (B4); about 5 V when off (B3)",
     "J6.1 to daughter U2 VDD (S1-S5, DCLK) and the two pulse limiters (PWRA / PWRB)",
     "OK B3, B4, C4; which IC TBD (A16)"],
    ["+9V (low rail)", "Boost converter: U2 + 10 uH inductor + D2 (hypothesis)", "IO1 HIGH",
     "7.6 V unloaded (B4); about 5 V when off (B3)", "J6.2 to daughter U1 VDD (D1-D3, CSYNC)",
     "OK B3, B4, C4; which IC TBD (A16)"],
    ["J7_VBUS", "The Pi's 5 V through the W2 cable", "n/a",
     "With J4 on, this firmware running and the Pi unplugged: about 2.5 V open-circuit, 1.3 V into 1 kohm, "
     "so a ~1 kohm source (B5)",
     "No path to +5V_IN seen with this firmware (B5); a GPIO-switched path isn't ruled out and the stock "
     "firmware wasn't tested. Probably only U93's VBUS pin, back-fed from the D+ pull-up; U93 identity "
     "unverified (A14)",
     "OK B5 2026-11-16"],
]
POWER_NOTES = [
    "The rail names '+16V' and '+9V' come from the reference design. PolyDye runs them at about 12.6 V and 7.6 V.",
    "Hypothesis for which boost makes which rail [PHOTO]: R3 is marked 124 (120 kohm) and R7 12C (13.0 kohm) next to "
    "the top boost; next to U2 a resistor reads 583 or 683 and another 12C. As feedback dividers with a 1.23 V "
    "reference they give 1.23 x (1 + 120/13) = 12.6 V and 1.23 x (1 + 68/13) = 7.7 V, which matches B4. "
    "Not verified: check A16.",
    "With the boosts off, the 5 V input passes through each inductor and diode, so J6 reads about 5 V (B3).",
    "Sprite_tm measured the high rail needing bursts of 400 mA or more while firing; the low rail only a few mA [REF].",
]

# ------------------------------------------------------------------------------------------------------------
# End-to-end signal chain. FPC pin and pogo are TBD until C5, D1-D3 are done.
CHAIN_COLS = ["Bus bit", "Signal", "GPIO (pad)", "J5 = header pin", "Daughter stage", "In -> out pin",
              "High level", "Cartridge pad", "Daughter FPC pin", "Pogo pin", "Basis"]
_B_LVL = "GPIO and J5 OK A1-A5; bit [FW]; channel [REF] (C1/C2)"
CHAIN = [
    ["0", "D1", "IO10 (18)", "8", "U1 CD4504, channel B", "5 -> 4", "7.6 V", "D1", "TBD", "TBD", _B_LVL],
    ["1", "D2", "IO18 (11)", "4", "U1 channel C", "7 -> 6", "7.6 V", "D2", "TBD", "TBD", _B_LVL],
    ["2", "D3", "IO8 (12)", "2", "U1 channel E", "11 -> 12", "7.6 V", "D3", "TBD", "TBD", _B_LVL],
    ["3", "CSYNC", "IO9 (17)", "6", "U1 channel D", "9 -> 10", "7.6 V", "CSYNC", "TBD", "TBD", _B_LVL],
    ["4", "S2", "IO11 (19)", "10", "U2 CD4504, channel D", "9 -> 10", "12.6 V", "S2", "TBD", "TBD", _B_LVL],
    ["5", "S4", "IO47 (24)", "9", "U2 channel C", "7 -> 6", "12.6 V", "S4", "TBD", "TBD", _B_LVL],
    ["6", "S1", "IO21 (23)", "11", "U2 channel B", "5 -> 4", "12.6 V", "S1", "TBD", "TBD", _B_LVL],
    ["7", "S5", "IO14 (22)", "13", "U2 channel A", "3 -> 2", "12.6 V", "S5", "TBD", "TBD", _B_LVL],
    ["8", "DCLK", "IO13 (21)", "14", "U2 channel F", "14 -> 15", "12.6 V", "DCLK", "TBD", "TBD", _B_LVL],
    ["9", "S3", "IO12 (20)", "12", "U2 channel E", "11 -> 12", "12.6 V", "S3", "TBD", "TBD", _B_LVL],
    ["10", "F3 (fire A)", "IO48 (25)", "7", "Pulse limiter A: Q5 AO3400, C27, Q3 AO3401",
     "Q5 gate -> Q3 drain", "12.6 V pulse via R30 2.7 ohm", "PWRA", "TBD", "TBD",
     "GPIO and J5 OK A3/A5; bit [FW]; stage [REF] (C3)"],
    ["11", "F5 (fire B)", "IO17 (10)", "5", "Pulse limiter B: Q6 AO3400, C28, Q4 AO3401",
     "Q6 gate -> Q4 drain", "12.6 V pulse via R31 2.7 ohm", "PWRB", "TBD", "TBD",
     "GPIO and J5 OK A3/A5; bit [FW]; stage [REF] (C3)"],
    ["-", "+3V3", "module pad 2", "1", "U1, U2 pin 1 (VCC)", "-", "3.3 V", "-", "-", "-",
     "J5 OK A6, B1; CD4504 pin [REF]"],
    ["-", "GND", "module pad 1", "3", "U1, U2 pins 8, 13 (VSS, MODE)", "-", "0 V", "GND (two pads)", "TBD",
     "TBD", "J5 OK A6; CD4504 pins [REF]"],
    ["-", "TS, ID", "-", "-", "not used by the reference design", "-", "-", "TS, ID", "TBD", "TBD", "[REF]"],
]
CHAIN_NOTES = [
    "J5 and the daughter header share pin numbers because the ribbon is straight (W5).",
    "The bus is the ESP32-S3 LCD_CAM peripheral in i80 16-bit mode, so bit n is LCD data line n [FW].",
    "F3 / F5 heat the nozzles. They must stay LOW from reset; any bench work is with the cartridge removed.",
]

# ------------------------------------------------------------------------------------------------------------
PINOUT_COLS = ["Board", "Connector", "Pin", "Signal / net", "Goes to", "Basis"]
PINOUTS = [
    # main board
    ["Main", "J1 (5-pin header, prog/UART)", "1", "EN", "module pad 3 (reset)", "OK A11"],
    ["Main", "J1", "2", "RXD0", "module pad 36", "OK A11"],
    ["Main", "J1", "3", "TXD0", "module pad 37", "OK A11"],
    ["Main", "J1", "4", "IO0 (boot strap)", "module pad 27", "OK A11"],
    ["Main", "J1", "5", "GND", "GND", "OK A11"],
    ["Main", "J4 (USB-C, power)", "VBUS", "+5V_IN", "U6, both boosts", "OK in use"],
    ["Main", "J4", "CC1 / CC2", "J4_CC1 / J4_CC2", "R23 / R24, 5.1 kohm (marked 512) to GND, assumed", "[PHOTO]"],
    ["Main", "J4", "D+ / D-", "not traced", "probably unused (power-only port)", "TBD"],
    ["Main", "J4", "GND", "GND", "", "OK in use"],
    ["Main", "J5 (2x7, ribbon)", "1-14", "see the signal chain table", "daughter header, same pin", "OK A1-A6"],
    ["Main", "J6 (3-pin JST)", "1", "+16V rail (12.6 V)", "daughter U2 VDD, pulse limiters", "OK B4, C4"],
    ["Main", "J6", "2", "+9V rail (7.6 V)", "daughter U1 VDD", "OK B4, C4"],
    ["Main", "J6", "3", "GND", "", "OK B3"],
    ["Main", "J7 (USB-C, native USB)", "D+ / D-", "USB_DP / USB_DN", "IO20 (pad 14) / IO19 (pad 13)",
     "OK functionally (enumerates as a USB device); A12 beep not done"],
    ["Main", "J7", "VBUS", "J7_VBUS",
     "U93 VBUS pin (assumed); no 5 V path seen with this firmware, GPIO switch not ruled out",
     "OK B5 2026-11-16 (this firmware); U93 [PHOTO]"],
    ["Main", "J7", "CC1 / CC2", "J7_CC1 / J7_CC2", "R5 / R6, 5.1 kohm (marked 512) to GND, assumed", "[PHOTO]"],
    ["Main", "J7", "GND", "GND", "", "OK in use"],
    ["Main", "microSD socket", "CLK, CMD", "SD_CLK, SD_CMD", "IO15, IO16", "OK card mounts (4-bit)"],
    ["Main", "microSD socket", "DAT0-DAT3", "SD_D0-SD_D3", "IO6, IO7, IO4, IO5", "OK card mounts (4-bit)"],
    ["Main", "microSD socket", "card detect", "SD_CD", "IO39, active-low (0 = card in)", "OK A9"],
    ["Main", "Tact switch", "2 legs", "unknown GPIO", "not EN, not IO0 (A10)", "TBD (A15)"],
    # daughter board
    ["Daughter", "2x7 header", "1-14", "same as main J5", "CD4504 inputs and AO3400 gates", "[REF] (C1-C3)"],
    ["Daughter", "3-pin JST", "?", "+16V rail", "U2 pin 16, pulse limiters", "OK C4 (rail); pin TBD (C6)"],
    ["Daughter", "3-pin JST", "?", "+9V rail", "U1 pin 16", "OK C4 (rail); pin TBD (C6)"],
    ["Daughter", "3-pin JST", "?", "GND", "", "pin TBD (C6)"],
    ["Daughter", "J1 (16-way FPC)", "?", "HV_D1-D3, HV_CSYNC, HV_S1-S5, HV_DCLK, HV_PWRA/B, GND",
     "interface board over W7", "16-way [PHOTO]; pins TBD (C5)"],
    # interface board
    ["Interface", "FPC (16-way)", "1-16", "one trace per pin", "one pogo pin each (16 traces seen)", "[PHOTO]"],
    ["Interface", "16 pogo pins", "2 clusters: 9 + 7", "one per cartridge pad",
     "legible silk: J4, J21, J26, J27, J28, J31, J33", "[PHOTO]; map TBD (D1)"],
]

# ------------------------------------------------------------------------------------------------------------
PARTS_COLS = ["Board", "Ref", "Part / marking", "Function", "Basis"]
PARTS = [
    ["Main", "(module)", "ESP32-S3-WROOM-1-N8R8, marked MCN8R8", "8 MB flash, 8 MB octal PSRAM (uses IO35-37)",
     "OK (esptool)"],
    ["Main", "U6", "SOT-223, marked 'TJ 25'", "3.3 V regulator from +5V_IN (assumed LDO); TP3 next to it",
     "[PHOTO]; 3.3 V OK B1"],
    ["Main", "(top boost IC)", "small SOT-23 style IC, designator not legible", "Boost converter for one rail",
     "[PHOTO]"],
    ["Main", "U2", "small SOT-23 style IC", "Boost converter for the other rail", "[PHOTO]"],
    ["Main", "(2 inductors)", "marked 100 (10 uH), designators hidden under the parts", "Boost inductors",
     "[PHOTO]"],
    ["Main", "D1, D2", "SMA/SOD-123F style diodes", "Boost output diodes (assumed Schottky)", "[PHOTO]"],
    ["Main", "R3, R7", "124 (120 kohm), 12C (13.0 kohm)", "Feedback divider of the top boost? (gives 12.6 V)",
     "[PHOTO], hypothesis"],
    ["Main", "R13, R14", "583 or 683, 12C (13.0 kohm)", "Feedback divider of U2? (68 kohm gives 7.7 V)",
     "[PHOTO], hypothesis"],
    ["Main", "R1, R2, R15, R16", "R15, R16 marked 0 (0 ohm)", "Around the boosts; function TBD", "[PHOTO]"],
    ["Main", "C1, C3, C5, C6, C7", "ceramic", "Boost input / output capacitors (assumed)", "[PHOTO]"],
    ["Main", "C9, C10, C11, C16", "ceramic", "U6 input / output capacitors (assumed)", "[PHOTO]"],
    ["Main", "R23, R24", "512 (5.1 kohm)", "J4 CC pull-downs (USB-C sink), assumed", "[PHOTO]"],
    ["Main", "R5, R6", "512 (5.1 kohm)", "J7 CC pull-downs (USB-C device), assumed", "[PHOTO]"],
    ["Main", "U93 (6-pin IC by J7)", "SOT-23-6, marking not read",
     "Probably a USB ESD array on D+/D- with its VBUS pin on J7 VBUS (fits the B5 reading)", "[PHOTO]; TBD (A14)"],
    ["Main", "R8-R12", "01C (10 kohm) x 5", "Next to the SD socket: CMD and DAT0-3 pull-ups (assumed)", "[PHOTO]"],
    ["Main", "C8, C12, C14, C15", "ceramic", "Module and SD decoupling (assumed)", "[PHOTO]"],
    ["Main", "D6 + R20", "LED, 331 (330 ohm)", "IO38 LED, active-high", "OK A8; R20 by adjacency"],
    ["Main", "D8 + R22", "LED, 331 (330 ohm)", "IO40 LED, active-high", "OK A8; R22 by adjacency"],
    ["Main", "D7 + R25", "LED, 01A (100 ohm)", "Function TBD", "[PHOTO]; TBD (A13)"],
    ["Main", "D3 + R17", "LED, 331 (330 ohm), next to J4", "Function TBD (power LED?)", "[PHOTO]; TBD (A13)"],
    ["Main", "D4 + R18, D5 + R19", "LEDs next to J6; R18 01B (1 kohm)", "Function TBD (rail LEDs?)",
     "[PHOTO]; TBD (A13)"],
    ["Main", "Tact switch + R21", "6 mm switch; R21 01C (10 kohm)", "User button on an unknown GPIO; R21 pull-up?",
     "OK A10 (not EN/IO0); GPIO TBD"],
    ["Main", "R4, C4, C13", "R4 01C (10 kohm)", "Near J1 and J4; EN pull-up / RC? TBD", "[PHOTO]"],
    ["Main", "R27", "0 (0 ohm)", "Near U6; link", "[PHOTO]"],
    ["Main", "TP1, TP3", "test pads", "TP1 by the top boost, TP3 by U6 (B2 not measured)", "[PHOTO]"],
    ["Main", "H3, H4", "mounting holes", "", "[PHOTO]"],
    ["Daughter", "U1", "TI CD4504BM (SOIC-16)", "Level shifter to the low rail: D1-D3, CSYNC",
     "OK C4 (rail); channels [REF]"],
    ["Daughter", "U2", "TI CD4504BM (SOIC-16)", "Level shifter to the high rail: S1-S5, DCLK",
     "OK C4 (rail); channels [REF]"],
    ["Daughter", "Q5, Q6", "AO3400 (N-MOSFET)", "Pulse limiter inputs (F3, F5), 10 kohm gate pull-downs R22, R23",
     "[REF] + [PHOTO]"],
    ["Daughter", "Q3, Q4", "AO3401 (P-MOSFET)", "Pulse limiter outputs PWRA, PWRB", "[REF] + [PHOTO]"],
    ["Daughter", "R30, R31", "2.7 ohm", "Series resistors from the high rail into the pulse limiters", "[REF]"],
    ["Daughter", "R18-R21", "1 kohm", "Pulse limiter bias", "[REF]"],
    ["Daughter", "C27, C28", "10 nF", "Coupling caps: end each fire pulse even if F3/F5 stick high", "[REF]"],
    ["Daughter", "C29-C33", "100 nF / 10 nF", "Rail decoupling and PWRA filter", "[REF]"],
    ["Daughter", "J1", "16-way FPC connector", "To the interface board", "[PHOTO]"],
    ["Interface", "FPC", "16-way FPC connector (designator not legible)", "From the daughter board", "[PHOTO]"],
    ["Interface", "J4, J21, J26, J27, J28, J31, J33 + 9 more", "pogo pins", "Press on the 16 cartridge pads",
     "[PHOTO]"],
]

# ------------------------------------------------------------------------------------------------------------
# Measurements still to do. Power-off continuity unless the row says otherwise; cartridge always removed.
OPEN_COLS = ["ID", "What", "How", "Fills in"]
_FPC_RULE = ("Number the FPC pins 1-16 from the end marked on the connector or silk; if neither end is marked, "
             "pin 1 is the left end with the component side up and the opening facing you. Note which rule you used")
OPEN_ITEMS = [
    ["C5", "Daughter FPC pin numbers",
     "Power off, FFC unplugged. " + _FPC_RULE + ". Beep each CD4504 output (U1 pins 4, 6, 10, 12; U2 pins 2, 4, "
     "6, 10, 12, 15), each AO3401 drain and GND (header pin 3) to the 16 J1 pins. Note any pin that beeps to "
     "nothing",
     "Signal chain: daughter FPC pin"],
    ["D2", "FFC pin correspondence (W7)",
     "Fit the FFC between daughter J1 and the interface board's FPC as in use, both numbered as in C5 / D1. Beep "
     "daughter J1 pin 1 to the interface FPC pins: it lands on pin 1 (straight) or pin 16 (reversed). Check "
     "pin 16 the same way",
     "Cables: W7"],
    ["D1", "Interface FPC to pogo map",
     "Interface board on its own. " + _FPC_RULE + ". Beep each FPC pin to the pogo tips and note the pogo's silk "
     "label, or its cluster (9 or 7) and position counted from the FPC end",
     "Signal chain: pogo pin"],
    ["D3", "Pads, TS and ID",
     "Name each pogo after the pad it lands on, from Sprite_tm's pad photo (README section 4). The pogo field is "
     "mirrored: the 9-pin cluster sits on the 9-pad side. TS is on the 7-pad side and ID on the 9-pad side, so "
     "the spare pogo in the 7-pin cluster is TS and the one in the 9-pin cluster is ID. Cross-check with "
     "everything fitted: beep a few CD4504 outputs straight to their pogo tips",
     "Signal chain: cartridge pad; TS / ID"],
    ["C1, C2", "CD4504 channels",
     "Power off. Ribbon plugged into both boards. Beep main J5 pins 8, 4, 2, 6 to U1 pins 5, 7, 11, 9, and "
     "J5 pins 13, 11, 9, 10, 12, 14 to U2 pins 3, 5, 7, 9, 11, 14. This checks the ribbon too",
     "Signal chain: daughter stage"],
    ["C3", "Fire inputs", "Power off. Beep J5.7 to the gate of one AO3400 and J5.5 to the other; each gate "
     "should also show about 10 kohm to GND", "Signal chain: pulse limiters"],
    ["C6", "Daughter JST pin order",
     "Power off, J6 lead unplugged. Beep each daughter JST pin to U2 pin 16 (high rail), U1 pin 16 (low rail) "
     "and U1 pin 8 (GND). Pin 1 is the square pad", "Pinouts: daughter JST"],
    ["A16", "Which boost makes which rail",
     "Power off. Beep the striped (cathode) end of D1 and of D2 to J6.1 and J6.2. Then read the inductor-side "
     "resistors: does R3 or R13 go to the diode cathode, and do R7 / R14 go to GND?",
     "Power rails; boost hypothesis"],
    ["A15", "Button GPIO",
     "Power off. Beep each leg of the tact switch to module pads 15 (IO3), 16 (IO46), 26 (IO45), 34 (IO41), "
     "35 (IO42), 38 (IO2) and to GND (pad 1) and 3V3 (pad 2). Also check R21 (10 kohm) from the GPIO leg to 3V3",
     "Pinouts: tact switch"],
    ["A13", "LEDs D3, D4, D5, D7",
     "Power off: beep the far end of R17, R18, R19, R25 to +5V_IN (J4 VBUS), J6.1, J6.2, 3V3 and the unknown "
     "module pads above. Or power on from J4 only and note which LEDs light, then again with `boost on`",
     "Parts: LED functions"],
    ["A12", "J7 data lines", "Power off. Beep J7 D+ / D- (A6/B6, A7/B7) to module pads 14 / 13. USB already "
     "works, so this only confirms the ESD chip passes them straight", "Pinouts: J7"],
    ["A14", "Parts by J7 and J4", "Read U93 (the 6-pin IC by J7) and U6 with a magnifier; beep U93 to J7 "
     "D+, D-, VBUS and GND, and R5 / R6 / R23 / R24 to the CC pins", "Parts: USB"],
    ["B2", "Test points", "J4 power only, stock firmware or `boost on`: measure TP1 and TP3 to GND",
     "Parts: TP1, TP3"],
]


def all_tables():
    """(key, title, columns, rows, notes) for every generated table, in document order."""
    return [
        ("cables", "Cables between boards", CABLES_COLS, CABLES, []),
        ("power", "Power rails", POWER_COLS, POWER, POWER_NOTES),
        ("chain", "Cartridge signal chain (ESP32-S3 to cartridge pad)", CHAIN_COLS, CHAIN, CHAIN_NOTES),
        ("pinouts", "Connector pinouts", PINOUT_COLS, PINOUTS, []),
        ("parts", "Parts identified on each board", PARTS_COLS, PARTS, []),
        ("open", "Open items: probe checklist", OPEN_COLS, OPEN_ITEMS,
         ["Safety: cartridge removed, J4 unplugged unless the row says otherwise. Use a meter, never a jumper "
          "wire, on the 12.6 V side. Brett does all probing."]),
    ]
