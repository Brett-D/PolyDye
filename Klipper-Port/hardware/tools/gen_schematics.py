"""Generate draft KiCad schematics for the PolyDye boards and how they are wired together.

Writes four KiCad projects under <output_dir>: main/, daughter/, interface/ and system/.
Connectivity is expressed with net labels on short wire stubs so the drawing stays
readable without hand routing; pins that line up across blocks are also joined by wires.
Shared facts (ribbon pinout, cartridge pads, revision) live in polydye_hw.py.
Run:  python gen_schematics.py <output_dir>
"""
import json
import os
import sys
import uuid

from polydye_hw import CONTACTS, DATE, REV, RIBBON

G = 2.54
FONT = "(effects (font (size 1.27 1.27)))"
HIDE = "(effects (font (size 1.27 1.27)) hide)"


_UID = {"ns": uuid.NAMESPACE_URL, "n": 0}


def uid():
    """Deterministic per sheet, so regenerating an unchanged sheet gives an identical file."""
    _UID["n"] += 1
    return str(uuid.uuid5(_UID["ns"], str(_UID["n"])))


def n(v):
    s = f"{v:.4f}".rstrip("0").rstrip(".")
    return "0" if s in ("-0", "") else s


def q(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'


class SymDef:
    """Rectangular symbol. left/right are lists of (number, name) or None for a gap row."""

    def __init__(self, lib, name, left, right, width=15.24, ref="U", kind="box", hide_names=False,
                 hide_numbers=False):
        self.lib_id = f"{lib}:{name}"
        self.name = name
        self.ref = ref
        self.kind = kind
        self.hide_names = hide_names
        self.hide_numbers = hide_numbers
        self.w = width
        self.pins = {}
        rows = max(len(left), len(right), 1)
        # The LED's light arrows reach y = G, so its reference text sits a little higher than other two-pin parts.
        self.top = G if kind == "box" else (G + 0.254 if kind == "LED" else 1.27)
        self.bottom = -(rows - 1) * G - G if kind == "box" else -1.27
        for side, items, x, ang in (("L", left, -width / 2 - G, 0), ("R", right, width / 2 + G, 180)):
            for i, p in enumerate(items):
                if p:
                    self.pins[p[0]] = (x, -i * G, ang, p[1], side)

    def lib_text(self, standalone=False):
        out = [f"(symbol {q(self.name if standalone else self.lib_id)}"]
        if self.kind != "box":
            out.append("(pin_numbers hide) (pin_names (offset 0) hide)")
        elif self.hide_names:
            out.append("(pin_names (offset 0) hide)")
        else:
            out.append(("(pin_numbers hide) " if self.hide_numbers else "") + "(pin_names (offset 0.508))")
        out.append("(in_bom yes) (on_board yes)")
        out.append(f'(property "Reference" {q(self.ref)} (at 0 {n(self.top + 1.27)} 0) {FONT})')
        out.append(f'(property "Value" {q(self.name)} (at 0 {n(self.bottom - 1.27)} 0) {FONT})')
        out.append(f'(property "Footprint" "" (at 0 0 0) {HIDE})')
        out.append(f'(property "Datasheet" "" (at 0 0 0) {HIDE})')
        stroke = "(stroke (width 0.254) (type default))"
        none = "(fill (type none))"

        def poly(*pts):
            return f"(polyline (pts {' '.join(f'(xy {n(x)} {n(y)})' for x, y in pts)}) {stroke} {none})"

        if self.kind == "R":
            g = f"(rectangle (start -2.54 0.889) (end 2.54 -0.889) {stroke} {none})"
        elif self.kind == "C":
            g = (poly((-0.508, 1.524), (-0.508, -1.524)) + poly((0.508, 1.524), (0.508, -1.524)) +
                 poly((-2.54, 0), (-0.508, 0)) + poly((0.508, 0), (2.54, 0)))
        elif self.kind == "L":
            g = "".join(f"(arc (start {n(x)} 0) (mid {n(x + 0.635)} 0.635) (end {n(x + 1.27)} 0) {stroke} {none})"
                        for x in (-2.54, -1.27, 0, 1.27))
        elif self.kind in ("D", "LED"):
            g = (poly((-1.27, 1.27), (-1.27, -1.27), (1.27, 0), (-1.27, 1.27)) + poly((1.27, 1.27), (1.27, -1.27)) +
                 poly((-2.54, 0), (-1.27, 0)) + poly((1.27, 0), (2.54, 0)))
            if self.kind == "LED":
                g += poly((-0.254, 1.524), (0.762, 2.54), (0.254, 2.54)) + poly((0.762, 2.54), (0.762, 2.032))
        else:
            g = (f"(rectangle (start {n(-self.w / 2)} {n(self.top)}) (end {n(self.w / 2)} {n(self.bottom)}) "
                 f"{stroke} (fill (type background)))")
        out.append(f"(symbol {q(self.name + '_0_1')} {g})")
        pins = []
        for num, (x, y, ang, name, _side) in self.pins.items():
            pins.append(f"(pin passive line (at {n(x)} {n(y)} {ang}) (length 2.54) "
                        f"(name {q(name)} {FONT}) (number {q(num)} {FONT}))")
        out.append(f"(symbol {q(self.name + '_1_1')} {' '.join(pins)})")
        out.append(")")
        return "\n".join(out)


def box(lib, name, left, right, width=15.24, ref="U", hide_names=False, hide_numbers=False):
    return SymDef(lib, name, left, right, width, ref, hide_names=hide_names, hide_numbers=hide_numbers)


def two_pin(lib, name, kind, ref):
    """Two-pin part drawn horizontally. Diodes and LEDs use pins A (left) and K (right)."""
    a, k = (("A", "A"), ("K", "K")) if kind in ("D", "LED") else (("1", "~"), ("2", "~"))
    return SymDef(lib, name, [a], [k], width=5.08, ref=ref, kind=kind)


class Sheet:
    def __init__(self, project, title, paper="A2"):
        _UID["ns"], _UID["n"] = uuid.uuid5(uuid.NAMESPACE_URL, f"polydye/{project}"), 0
        self.project = project
        self.title = title
        self.paper = paper
        self.root = uid()
        self.defs = {}
        self.items = []
        self.nets = {}
        self.ends = {}
        self.comments = []

    def use(self, sd):
        self.defs[sd.lib_id] = sd
        return sd

    def place(self, sd, ref, value, gx, gy, nets, notes="", footprint="", labels=True):
        """Place symbol at grid (gx, gy); nets maps pin number -> net name (None = leave open).

        labels=False draws the pin stubs without net labels; join them to labelled pins with link().
        labels can also be a set of pin numbers: only those get labels."""
        self.use(sd)
        X, Y = gx * G, gy * G
        props = [
            f'(property "Reference" {q(ref)} (at {n(X)} {n(Y - sd.top - 1.27)} 0) {FONT})',
            f'(property "Value" {q(value)} (at {n(X)} {n(Y - sd.bottom + 1.27)} 0) {FONT})',
            f'(property "Footprint" {q(footprint)} (at {n(X)} {n(Y)} 0) {HIDE})',
            f'(property "Datasheet" "" (at {n(X)} {n(Y)} 0) {HIDE})',
        ]
        if notes:
            props.append(f'(property "RE_Notes" {q(notes)} (at {n(X)} {n(Y)} 0) {HIDE})')
        pins = " ".join(f"(pin {q(p)} (uuid {q(uid())}))" for p in sd.pins)
        self.items.append(
            f"(symbol (lib_id {q(sd.lib_id)}) (at {n(X)} {n(Y)} 0) (unit 1) (in_bom yes) (on_board yes) "
            f"(dnp no) (uuid {q(uid())})\n" + "\n".join(props) + f"\n{pins}\n"
            f'(instances (project {q(self.project)} (path {q("/" + self.root)} (reference {q(ref)}) (unit 1)))))'
        )
        for num, net in nets.items():
            if num not in sd.pins:
                raise KeyError(f"{ref}: no pin {num}")
            if net is None:
                continue
            px, py, _ang, _name, side = sd.pins[num]
            cx, cy = X + px, Y - py
            ex = cx - G if side == "L" else cx + G
            self.items.append(f"(wire (pts (xy {n(cx)} {n(cy)}) (xy {n(ex)} {n(cy)})) "
                              f"(stroke (width 0) (type default)) (uuid {q(uid())}))")
            self.ends[(ref, num)] = (ex, cy)
            if labels is not True and (not labels or num not in labels):
                continue
            ang, just = (180, "right") if side == "L" else (0, "left")
            self.items.append(f"(label {q(net)} (at {n(ex)} {n(cy)} {ang}) "
                              f"(effects (font (size 1.27 1.27)) (justify {just} bottom)) (uuid {q(uid())}))")
            self.nets.setdefault(net, []).append(f"{ref}.{num}")

    def wire(self, x1, y1, x2, y2):
        self.items.append(f"(wire (pts (xy {n(x1)} {n(y1)}) (xy {n(x2)} {n(y2)})) "
                          f"(stroke (width 0) (type default)) (uuid {q(uid())}))")

    def link(self, a, b):
        """Wire two placed pins on the same row together, a and b = (ref, pin)."""
        (x1, y1), (x2, y2) = self.ends[a], self.ends[b]
        if abs(y1 - y2) > 1e-6:
            raise ValueError(f"link {a} -> {b}: pins are not on the same row")
        self.wire(x1, y1, x2, y2)

    def no_connect(self, sd, gx, gy, pins):
        for num in pins:
            px, py = sd.pins[num][:2]
            self.items.append(f"(no_connect (at {n(gx * G + px)} {n(gy * G - py)}) (uuid {q(uid())}))")

    def text(self, gx, gy, s, size=1.5, color=None):
        col = f" (color {color[0]} {color[1]} {color[2]} 1)" if color else ""
        self.items.append(f"(text {q(s)} (at {n(gx * G)} {n(gy * G)} 0) "
                          f"(effects (font (size {size} {size}){col}) (justify left top)) (uuid {q(uid())}))")

    def write(self, path):
        lib = "\n".join(d.lib_text() for d in self.defs.values())
        comments = " ".join(f"(comment {i + 1} {q(c)})" for i, c in enumerate(self.comments[:4]))
        body = "\n".join(self.items)
        txt = (f'(kicad_sch (version 20231120) (generator "eeschema") (generator_version "8.0")\n'
               f"(uuid {q(self.root)})\n(paper {q(self.paper)})\n"
               f"(title_block (title {q(self.title)}) (date {q(DATE)}) (rev {q(REV)}) "
               f"(company \"Reverse engineered - unverified\") {comments})\n"
               f"(lib_symbols\n{lib}\n)\n{body}\n"
               f'(sheet_instances (path "/" (page "1")))\n)\n')
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(txt)

    def write_library(self, out_dir):
        syms = "\n".join(d.lib_text(standalone=True) for d in self.defs.values())
        with open(os.path.join(out_dir, f"{LIB}.kicad_sym"), "w", encoding="utf-8", newline="\n") as f:
            f.write(f'(kicad_symbol_lib (version 20231120) (generator "polydye_re")\n{syms}\n)\n')
        with open(os.path.join(out_dir, "sym-lib-table"), "w", encoding="utf-8", newline="\n") as f:
            f.write(f'(sym_lib_table\n  (version 7)\n  (lib (name "{LIB}")(type "KiCad")'
                    f'(uri "${{KIPRJMOD}}/{LIB}.kicad_sym")(options "")(descr "PolyDye RE symbols"))\n)\n')

    def write_project(self, path):
        pro = {
            "meta": {"filename": os.path.basename(path), "version": 1},
            "sheets": [[self.root, "Root"]],
            "text_variables": {},
        }
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            json.dump(pro, f, indent=2)


LIB = "PolyDye"
RED = (194, 0, 0)

R = two_pin(LIB, "R", "R", "R")
C = two_pin(LIB, "C", "C", "C")
L = two_pin(LIB, "L", "L", "L")
D = two_pin(LIB, "D", "D", "D")
LED = two_pin(LIB, "LED", "LED", "D")


def header_2x7(name):
    return box(LIB, name, [(str(i), str(i)) for i in range(1, 15, 2)],
               [(str(i), str(i)) for i in range(2, 15, 2)], width=5.08, ref="J", hide_names=True)


def main_board(out_dir):
    s = Sheet("PolyDye_Main", "PolyDye main board v1.19 (ESP32-S3)", "A2")
    s.comments = [
        "GPIO use from the stock firmware; J1/J5/J6, D6/D8, SD-CD, boost EN measured",
        "Power, USB-C CC and LED parts: values from photos, wiring assumed",
        "Single-pin labels = not traced yet (button legs, LEDs D3/D4/D5/D7 drive)",
        "Unlabelled module pins: unused by firmware. Designators >= 90: placeholders",
    ]

    esp_left = [("1", "GND"), ("2", "3V3"), ("3", "EN"), ("4", "IO4"), ("5", "IO5"), ("6", "IO6"), ("7", "IO7"),
                ("8", "IO15"), ("9", "IO16"), ("10", "IO17"), ("11", "IO18"), ("12", "IO8"), ("13", "IO19"),
                ("14", "IO20"), ("15", "IO3"), ("16", "IO46"), ("17", "IO9"), ("18", "IO10"), ("19", "IO11"),
                ("20", "IO12"), ("41", "EPAD")]
    esp_right = [("40", "GND"), ("39", "IO1"), ("38", "IO2"), ("37", "TXD0"), ("36", "RXD0"), ("35", "IO42"),
                 ("34", "IO41"), ("33", "IO40"), ("32", "IO39"), ("31", "IO38"), ("30", "IO37"), ("29", "IO36"),
                 ("28", "IO35"), ("27", "IO0"), ("26", "IO45"), ("25", "IO48"), ("24", "IO47"), ("23", "IO21"),
                 ("22", "IO14"), ("21", "IO13")]
    esp = box(LIB, "ESP32-S3-WROOM-1", esp_left, esp_right, width=20.32)
    s.place(esp, "MOD1", "ESP32-S3-WROOM-1-N8R8", 40, 20, {
        "1": "GND", "2": "+3V3", "3": "EN", "4": "SD_D2", "5": "SD_D3", "6": "SD_D0", "7": "SD_D1",
        "8": "SD_CLK", "9": "SD_CMD", "10": "CART_F5", "11": "CART_D2", "12": "CART_D3", "13": "USB_DN",
        "14": "USB_DP", "17": "CART_CSYNC", "18": "CART_D1", "19": "CART_S2", "20": "CART_S3", "41": "GND",
        "40": "GND", "39": "IO1_BOOST_EN", "37": "UART0_TX", "36": "UART0_RX", "33": "IO40_LED",
        "32": "SD_CD", "31": "IO38_LED", "27": "IO0_BOOT", "25": "CART_F3", "24": "CART_S4", "23": "CART_S1",
        "22": "CART_S5", "21": "CART_DCLK",
    }, notes="Module marking MCN8R8 = 8 MB flash, 8 MB octal PSRAM (IO35-37 used by PSRAM)")

    j5 = header_2x7("Conn_02x07_Odd_Even")
    s.place(j5, "J5", "To daughter board (2x7 ribbon)", 90, 20, RIBBON,
            notes="Pin 1 = square pad / '+' silk. Even pins and 5/7/9/11/13 traced on bottom layer to module fan-out vias")

    sd = box(LIB, "MicroSD_4bit", [("5", "CLK"), ("3", "CMD"), ("7", "DAT0"), ("8", "DAT1"), ("1", "DAT2"),
                                    ("2", "DAT3"), ("CD", "CD_SW")], [("4", "VDD"), ("6", "VSS")], width=15.24)
    s.place(sd, "J91", "microSD socket (SDMMC 4-bit)", 40, 80, {
        "5": "SD_CLK", "3": "SD_CMD", "7": "SD_D0", "8": "SD_D1", "1": "SD_D2", "2": "SD_D3", "CD": "SD_CD",
        "4": "+3V3", "6": "GND"}, notes="Pins from firmware sdmmc_slot_config; IO39 read before mount = card detect")

    usb_pwr = box(LIB, "USB_C_Power", [("A4", "VBUS"), ("A5", "CC1"), ("B5", "CC2"), ("A1", "GND")], [],
                  width=12.7, ref="J")
    s.place(usb_pwr, "J4", "USB-C power in (5.1 V supply)", 90, 50,
            {"A4": "+5V_IN", "A5": "J4_CC1", "B5": "J4_CC2", "A1": "GND"},
            notes="The board's only power input (B5). D+/D- not traced, probably unused")
    s.place(R, "R23", "5K1", 104, 50, {"1": "J4_CC1", "2": "GND"},
            notes="[PHOTO] marked 512, beside J4. Assumed CC pull-down; which CC pin not traced")
    s.place(R, "R24", "5K1", 104, 53, {"1": "J4_CC2", "2": "GND"},
            notes="[PHOTO] marked 512, beside J4. Assumed CC pull-down; which CC pin not traced")

    usb_dev = box(LIB, "USB_C_Device", [("A4", "VBUS"), ("A6", "D+"), ("A7", "D-"), ("A5", "CC1"), ("B5", "CC2"),
                                        ("A1", "GND")], [], width=12.7, ref="J")
    s.place(usb_dev, "J7", "USB-C to the Pi (ESP32-S3 native USB, device)", 90, 62, {
        "A4": "J7_VBUS", "A6": "USB_DP", "A7": "USB_DN", "A5": "J7_CC1", "B5": "J7_CC2", "A1": "GND"},
            notes="IO19/20 are the fixed USB pins; enumerates as a USB device (2x CDC, 303A:4002). "
                  "With this firmware VBUS shows no path to +5V_IN (B5); a GPIO switch isn't ruled out. "
                  "It goes to U93 (assumed)")
    s.place(R, "R5", "5K1", 104, 63, {"1": "J7_CC1", "2": "GND"},
            notes="[PHOTO] marked 512, beside J7. Assumed CC pull-down (device role)")
    s.place(R, "R6", "5K1", 104, 66, {"1": "J7_CC2", "2": "GND"},
            notes="[PHOTO] marked 512, beside J7. Assumed CC pull-down (device role)")
    esd = box(LIB, "USB_ESD_6pin", [("IO1", "I/O1"), ("IO2", "I/O2"), ("VBUS", "VBUS")], [("GND", "GND")],
              width=15.24, ref="U", hide_numbers=True)
    s.place(esd, "U93", "USB protection IC (6-pin, identity TBD)", 124, 62,
            {"IO1": "USB_DP", "IO2": "USB_DN", "VBUS": "J7_VBUS", "GND": "GND"},
            notes="[PHOTO] SOT-23-6 beside J7 with traces to J7 D+/D-; assumed USB ESD array (USBLC6-2 style), "
                  "pins named by function. B5 (this firmware): no path from J7 VBUS to +5V_IN seen; with the board running and J7 "
                  "unplugged it reads ~2.5 V from ~1 kohm, consistent with the D+ pull-up back-feeding this "
                  "IC's VBUS pin. Unverified (A14)")

    jst = box(LIB, "Conn_01x03", [("1", "1"), ("2", "2"), ("3", "3")], [], width=5.08, ref="J")
    s.place(jst, "J6", "JST 3-pin: 1 = +16V rail, 2 = +9V rail, 3 = GND", 90, 78,
            {"1": "+16V", "2": "+9V", "3": "GND"},
            notes="B4: 12.6 V / 7.6 V / 0 V with IO1 HIGH (unloaded); about 5 V / 5 V with the boosts off (B3). "
                  "Feeds daughter board through the 'inverted' JST cable")

    hdr5 = box(LIB, "Conn_01x05", [(str(i), str(i)) for i in range(1, 6)], [], width=5.08, ref="J")
    s.place(hdr5, "J1", "Prog/UART header: 1 EN, 2 RXD0, 3 TXD0, 4 IO0, 5 GND", 90, 90,
            {"1": "EN", "2": "UART0_RX", "3": "UART0_TX", "4": "IO0_BOOT", "5": "GND"},
            notes="A11 continuity-verified 2026-11-15")

    sw = box(LIB, "SW_Push", [("1", "1")], [("2", "2")], width=5.08, ref="SW")
    s.place(sw, "SW91", "Tact switch: not EN, not IO0 (A10); GPIO TBD", 90, 104, {"1": "SW_1", "2": "SW_2"},
            notes="R21 (10K, marked 01C) sits next to it, maybe its pull-up")

    # Boost converters: IC + 10 uH inductor + diode is a standard boost; pin numbers of the ICs are unknown.
    boost = box(LIB, "Boost_IC", [("VIN", "VIN"), ("EN", "EN"), ("GND", "GND")], [("SW", "SW"), ("FB", "FB")],
                width=15.24, hide_numbers=True)
    for ref, value, gy, tag, ind, dio, rtop, rtop_v, rbot, rail, note in (
            ("U91", "Boost IC #1 (top; designator not legible)", 16, "1", "L91", "D1", "R3", "120K", "R7", "+16V",
             "R3 marked 124, R7 marked 12C (13K0)"),
            ("U2", "Boost IC #2 (by U2 silk)", 30, "2", "L92", "D2", "R13", "68K?", "R14", "+9V",
             "R13 marked 583 or 683 (photo unclear); R14 (by proximity) marked 12C (13K0)")):
        s.place(boost, ref, value, 140, gy, {"VIN": "+5V_IN", "EN": "IO1_BOOST_EN", "GND": "GND",
                                              "SW": f"BOOST{tag}_SW", "FB": f"BOOST{tag}_FB"},
                notes="[PHOTO] small SOT-23 style IC, marking not read. IO1 HIGH enables both boosts "
                      "(B4, functional; EN trace not followed). Which IC makes which rail: hypothesis, check A16")
        s.place(L, ind, "10uH", 160, gy - 2, {"1": "+5V_IN", "2": f"BOOST{tag}_SW"},
                notes="[PHOTO] marked 100; silk designator hidden under the part")
        s.place(D, dio, "Schottky?", 160, gy + 1, {"A": f"BOOST{tag}_SW", "K": rail}, notes="[PHOTO] SMA-style diode")
        s.place(R, rtop, rtop_v, 160, gy + 4, {"1": rail, "2": f"BOOST{tag}_FB"},
                notes=f"[PHOTO] hypothesis: feedback divider top. {note}")
        s.place(R, rbot, "13K", 160, gy + 7, {"1": f"BOOST{tag}_FB", "2": "GND"},
                notes=f"[PHOTO] hypothesis: feedback divider bottom. {note}")
    ldo = box(LIB, "LDO_Block", [("VIN", "VIN"), ("GND", "GND")], [("VOUT", "VOUT")], width=15.24,
              hide_numbers=True)
    s.place(ldo, "U6", "3V3 regulator (SOT-223, marked TJ 25)", 140, 44, {"VIN": "+5V_IN", "GND": "GND",
                                                                         "VOUT": "+3V3"},
            notes="[PHOTO] assumed LDO; +3V3 = 3.3 V measured on J5.1 (B1). TP3 next to it")

    # LEDs: resistor beside each LED on the silk. D6 / D8 drive measured (A8), the rest TBD (A13).
    for gy, res, rval, led, drive in ((56, "R20", "330R", "D6", "IO38_LED"), (60, "R22", "330R", "D8", "IO40_LED"),
                                      (64, "R25", "100R", "D7", "D7_DRV_TBD"), (68, "R17", "330R", "D3", "D3_DRV_TBD"),
                                      (72, "R18", "1K", "D4", "D4_DRV_TBD"), (76, "R19", "?", "D5", "D5_DRV_TBD")):
        known = drive.startswith("IO")
        s.place(R, res, rval, 140, gy, {"1": drive, "2": f"LED_{led}"},
                notes="[PHOTO] value from marking; series resistor by adjacency")
        s.place(LED, led, "LED" if known else "LED (function TBD)", 156, gy, {"A": f"LED_{led}", "K": "GND"},
                notes="Active-high, verified A8" if known else "Drive source and polarity TBD (A13)")

    s.text(176, 12, "BOOST HYPOTHESIS [PHOTO], check A16:\n"
                    "R3 = 124 (120K), R7 = 12C (13K0) next to boost #1.\n"
                    "Next to U2: 583 or 683, and 12C (13K0).\n"
                    "As FB dividers with a 1.23 V reference:\n"
                    "  1.23 x (1 + 120/13) = 12.6 V (measured 12.6 V, B4)\n"
                    "  1.23 x (1 + 68/13)  =  7.7 V (measured 7.6 V, B4)\n"
                    "So boost #1 would be the '+16V' rail and U2 the '+9V' rail.\n"
                    "Boosts off: J6 reads about 5 V (input through L and D, B3).", size=1.4)
    s.text(176, 56, "SEEN ON THE BOARD, WIRING NOT TRACED [PHOTO]:\n"
                    "  R8-R12   10K (01C) x5 beside the SD socket: CMD/DAT0-3 pull-ups?\n"
                    "  C14, C15 beside the SD socket; C8, C12 beside the module\n"
                    "  C1, C3, C5, C6, C7 around the boosts; R1, R2; R15, R16 (0R)\n"
                    "  C9, C10, C11, C16, R27 (0R) around U6\n"
                    "  R4 10K (01C), C4, C13 near J1 / J4: EN pull-up / RC?\n"
                    "  R21 10K (01C) beside the tact switch\n"
                    
                    "  TP1 (by boost #1), TP3 (by U6); H3, H4 mounting holes\n"
                    "Button GPIO is probably one of the unlabelled module pads:\n"
                    "  IO2, IO3, IO41, IO42, IO45, IO46 (A15)", size=1.4)

    s.text(4, 130, "CONFIRMED FROM FIRMWARE (ESP-IDF 5.0.6 image, LCD_CAM i80 16-bit bus @ 3.333 MHz):\n"
                   "  bus bit -> GPIO: 0 D1=IO10, 1 D2=IO18, 2 D3=IO8, 3 CSYNC=IO9, 4 S2=IO11, 5 S4=IO47,\n"
                   "  6 S1=IO21, 7 S5=IO14, 8 DCLK=IO13, 9 S3=IO12, 10 F3/PWRA=IO48, 11 F5/PWRB=IO17\n"
                   "  IO1 = output driven HIGH at boot -> boost enable for both rails (bench B4)\n"
                   "  IO38 / IO40 = LEDs D6 / D8, active-high (bench A8)\n"
                   "  IO39 = input w/ pull-up, read before SD mount (card detect)\n"
                   "  SD: CLK=IO15 CMD=IO16 D0=IO6 D1=IO7 D2=IO4 D3=IO5", size=1.6)
    s.text(4, 150, "SAFETY: IO48 / IO17 fire the nozzle heaters through the daughter-board pulse limiter.\n"
                   "Custom firmware must hold them LOW from reset. Remove the cartridge while probing.",
           size=2, color=RED)
    s.write(os.path.join(out_dir, "PolyDye_Main.kicad_sch"))
    s.write_project(os.path.join(out_dir, "PolyDye_Main.kicad_pro"))
    s.write_library(out_dir)
    return s


def daughter_board(out_dir):
    s = Sheet("PolyDye_Daughter", "PolyDye daughter board (cartridge driver)", "A2")
    s.comments = [
        "Topology = Sprite_tm Magic Brush sch_cart (C27-C33, R18-R31, Q4, Q6 match silk)",
        "U1 by header = +9V rail, U2 by JST = +16V rail (C4); channels [REF] (C1/C2)",
        "J1 = 16-way FPC (photo); its pin numbers are placeholders until C5 / D1 are traced",
        "JST pin order TBD (inverted cable). Designators >= 90 are placeholders (not on silk)",
    ]
    hdr = header_2x7("Conn_02x07_Odd_Even")
    s.place(hdr, "J91", "From main board J5 (2x7 ribbon)", 14, 20, RIBBON,
            notes="Straight vertical 2x7 header: the ribbon's IDC socket plugs straight down (photos). Pin 7 traced on "
                  "bottom layer toward the MOSFET area (consistent with F3)")
    jst = box(LIB, "Conn_01x03", [("1", "1"), ("2", "2"), ("3", "3")], [], width=5.08, ref="J")
    s.place(jst, "J92", "JST 3-pin from main J6 (ORDER TBD)", 14, 44, {"1": "JST_1", "2": "JST_2", "3": "JST_3"})

    lvl = box(LIB, "CD4504B", [("1", "VCC"), ("3", "Ain"), ("5", "Bin"), ("7", "Cin"), ("9", "Din"), ("11", "Ein"),
                               ("14", "Fin"), ("13", "MODE")],
              [("16", "VDD"), ("2", "Aout"), ("4", "Bout"), ("6", "Cout"), ("10", "Dout"), ("12", "Eout"),
               ("15", "Fout"), ("8", "VSS")], width=15.24)
    s.place(lvl, "U1", "CD4504B (9 V side, ref U12)", 44, 20, {
        "1": "+3V3", "16": "+9V", "8": "GND", "13": "GND", "3": "GND", "14": "GND",
        "5": "CART_D1", "4": "HV_D1", "7": "CART_D2", "6": "HV_D2", "9": "CART_CSYNC", "10": "HV_CSYNC",
        "11": "CART_D3", "12": "HV_D3"},
            notes="Next to the header. C4: pin 16 = 7.6 V with the boost on. Channels from reference (C1)")
    s.no_connect(lvl, 44, 20, ["2", "15"])
    s.place(lvl, "U2", "CD4504B (16 V side, ref U13)", 44, 44, {
        "1": "+3V3", "16": "+16V", "8": "GND", "13": "GND",
        "3": "CART_S5", "2": "HV_S5", "5": "CART_S1", "4": "HV_S1", "7": "CART_S4", "6": "HV_S4",
        "9": "CART_S2", "10": "HV_S2", "11": "CART_S3", "12": "HV_S3", "14": "CART_DCLK", "15": "HV_DCLK"},
            notes="Next to the JST. C4: pin 16 = 12.6 V with the boost on. Channels from reference (C2)")

    for ref, net in (("C29", "+3V3"), ("C30", "+9V"), ("C31", "+3V3"), ("C32", "+16V")):
        idx = int(ref[1:]) - 29
        s.place(C, ref, "100n", 72, 20 + idx * 4, {"1": net, "2": "GND"})

    nmos = box(LIB, "AO3400", [("1", "G")], [("3", "D"), ("2", "S")], width=10.16, ref="Q")
    pmos = box(LIB, "AO3401", [("1", "G")], [("2", "S"), ("3", "D")], width=10.16, ref="Q")

    def pulse_stage(gy, tag, inp, out, q_p, q_n, r_ser, r_drv, r_gate, r_pd, c_cpl, c_out):
        p16, drv, gate = f"P16_{tag}", f"DRV_{tag}", f"GATE_{tag}"
        s.place(R, r_ser, "2R7", 96, gy, {"1": "+16V", "2": p16})
        s.place(R, r_drv, "1K", 96, gy + 4, {"1": p16, "2": drv})
        s.place(R, r_gate, "1K", 96, gy + 8, {"1": p16, "2": gate})
        s.place(C, c_cpl, "10n", 96, gy + 12, {"1": drv, "2": gate})
        s.place(nmos, q_n, "AO3400", 116, gy, {"1": inp, "3": drv, "2": "GND"})
        s.place(R, r_pd, "10K", 116, gy + 6, {"1": inp, "2": "GND"})
        s.place(pmos, q_p, "AO3401", 136, gy, {"1": gate, "2": p16, "3": out})
        s.place(C, c_out, "10n", 136, gy + 6, {"1": out, "2": "GND"})

    pulse_stage(20, "A", "CART_F3", "HV_PWRA", "Q3", "Q5", "R30", "R18", "R19", "R22", "C27", "C33")
    pulse_stage(44, "B", "CART_F5", "HV_PWRB", "Q4", "Q6", "R31", "R20", "R21", "R23", "C28", "C91")

    cart = box(LIB, "HP63_Cartridge_Contacts", [
        ("1", "S3"), ("2", "DCLK"), ("3", "D1"), ("4", "TS"), ("5", "D2"), ("6", "GND"), ("7", "PWRA"),
        ("8", "ID")], [
        ("9", "PWRB"), ("10", "S5"), ("11", "D3"), ("12", "CSYNC"), ("13", "S1"), ("14", "S4"), ("15", "S2"),
        ("16", "GND")], width=20.32, ref="J")
    s.place(cart, "J1", "16-way FPC -> interface board -> HP 63/302/123/803 pads (PIN NUMBERS TBD, C5)", 120, 76, {
        "1": "HV_S3", "2": "HV_DCLK", "3": "HV_D1", "5": "HV_D2", "6": "GND", "7": "HV_PWRA",
        "9": "HV_PWRB", "10": "HV_S5", "11": "HV_D3", "12": "HV_CSYNC", "13": "HV_S1", "14": "HV_S4",
        "15": "HV_S2", "16": "GND"},
            notes="Names = Sprite_tm cartridge pinout. TS/ID unused in reference design")
    s.no_connect(cart, 120, 76, ["4", "8"])

    s.text(4, 100, "Pulse limiter (per stage): F3/F5 high -> AO3400 pulls DRV low -> 10n couples AO3401 gate low ->\n"
                   "PWRA/PWRB sourced from +16V through 2R7 until the 10n recharges via 1K (~tens of us max).\n"
                   "Data/strobe lines: CD4504 shifts 3.3 V logic to 9 V (D1-D3, CSYNC) and 16 V (S1-S5, DCLK).",
           size=1.6)
    s.text(4, 112, "Rails: +16V must supply >=400 mA bursts; +9V only a few mA (Sprite_tm measurements).\n"
                   "PolyDye runs them at 12.6 V and 7.6 V (main J6, B4); the net names keep the reference labels.",
           size=1.6)
    s.write(os.path.join(out_dir, "PolyDye_Daughter.kicad_sch"))
    s.write_project(os.path.join(out_dir, "PolyDye_Daughter.kicad_pro"))
    s.write_library(out_dir)
    return s


def interface_board(out_dir):
    s = Sheet("PolyDye_Interface", "PolyDye interface board (FPC to pogo pins)", "A4")
    s.comments = [
        "Passive: 16-way FPC connector to 16 pogo pins on the cartridge pads [PHOTO]",
        "16 traces seen, one per pin; which FPC pin goes to which pogo is TBD (D1)",
        "Pogo pins are numbered here by the FPC pin they connect to, not by position",
        "Designators >= 90 are placeholders (not legible on silk)",
    ]
    fpc = box(LIB, "FPC_16", [], [(str(i), str(i)) for i in range(1, 17)], width=5.08, ref="J", hide_names=True)
    s.place(fpc, "J91", "16-way FPC from daughter J1 (pin 1 end TBD)", 18, 12,
            {str(i): f"IF_{i}" for i in range(1, 17)})
    pogo = box(LIB, "Pogo_16", [(str(i), "pad?") for i in range(1, 17)], [], width=15.24, ref="J")
    s.place(pogo, "J90", "16 pogo pins, clusters of 9 + 7", 50, 12, {str(i): f"IF_{i}" for i in range(1, 17)},
            notes="Legible silk: J4, J21, J26, J27, J28, J31, J33. The other nine labels are hidden by the pins")
    for i in range(1, 17):
        s.link(("J91", str(i)), ("J90", str(i)))

    left = ", ".join(c for c, side in CONTACTS if side == "L")
    right = ", ".join(c for c, side in CONTACTS if side == "R")
    s.text(64, 10, "CARTRIDGE PADS (HP 63/302/123/803, Sprite_tm's naming, contact side) [REF]:\n"
                   f"  side with 7: {left}\n"
                   f"  side with 9: {right}\n"
                   "The pogo field faces the pads, so it is mirrored: 9-pin cluster <-> 9-pad side.\n"
                   "TS and ID are unused by the reference design.", size=1.5)
    s.text(8, 36, "TO FILL IN (power off, cartridge out; SCHEMATICS.md section 5):\n"
                   "  C5  daughter board: CD4504 outputs, AO3401 drains, GND -> its FPC pins\n"
                   "  D2  FFC fitted: daughter J1 pin 1 -> interface FPC pin 1 (straight) or 16 (reversed)\n"
                   "  D1  this board on its own: each FPC pin -> pogo (silk label, or cluster + position)\n"
                   "  D3  name each pogo by its pad (mirrored); spare pogo in the 7-cluster = TS, 9-cluster = ID\n"
                   "FPC pin 1 = the marked end; if unmarked, the left end with parts up and the opening\n"
                   "facing you.", size=1.5)
    s.write(os.path.join(out_dir, "PolyDye_Interface.kicad_sch"))
    s.write_project(os.path.join(out_dir, "PolyDye_Interface.kicad_pro"))
    s.write_library(out_dir)
    return s


def system_sheet(out_dir):
    """Every board and cable in Brett's setup. Cables between lined-up connectors are drawn as wires; the net
    label sits at the source end only, so the destination pins show where each wire lands."""
    s = Sheet("PolyDye_System", "PolyDye system interconnect", "A3")
    s.comments = [
        "Blocks = boards, pins = connector contacts, wires/labels = cable conductors W1-W8",
        "J1/J5/J6/J7 measured (README s.5); daughter channels and pads [REF]",
        "Daughter JST pin order (C6) and the FPC / FFC / pogo pin numbers (C5, D1-D3) are TBD",
        "Not drawn: Pi and printer power supplies, steppers, heaters, the printer's own wiring",
    ]
    sig = {k: v.replace("CART_", "") for k, v in RIBBON.items()}

    def blk(name, left, right, width):
        return box(LIB, name, left, right, width=width, ref="A", hide_numbers=True)

    psu = box(LIB, "USB_C_Supply", [], [("VBUS", "VBUS"), ("GND", "GND")], width=15.24, ref="PS",
              hide_numbers=True)
    s.place(psu, "PS1", "5.1 V USB-C supply (W1 to J4)", 14, 10, {"VBUS": "+5V_IN", "GND": "GND"})
    pi = blk("Raspberry_Pi_3", [], [
        ("A.VBUS", "USB1:VBUS"), ("A.DP", "USB1:D+"), ("A.DN", "USB1:D-"), ("A.GND", "USB1:GND"), None,
        ("B.VBUS", "USB2:VBUS"), ("B.DP", "USB2:D+"), ("B.DN", "USB2:D-"), ("B.GND", "USB2:GND")], 20.32)
    s.place(pi, "A1", "Raspberry Pi 3, Klipper host (W2, W3)", 14, 18, {
        "A.VBUS": "J7_VBUS", "A.DP": "USB_DP", "A.DN": "USB_DN", "A.GND": "GND",
        "B.VBUS": "PRN_VBUS", "B.DP": "PRN_DP", "B.DN": "PRN_DN", "B.GND": "GND"})
    prn = blk("Printer_Mainboard", [], [("VBUS", "USB:VBUS"), ("DP", "USB:D+"), ("DN", "USB:D-"),
                                        ("GND", "USB:GND")], 20.32)
    s.place(prn, "A2", "Ender 3 V2 mainboard, STM32F103 + CH340 (W3)", 14, 33,
            {"VBUS": "PRN_VBUS", "DP": "PRN_DP", "DN": "PRN_DN", "GND": "GND"})
    ft = blk("FT232RL_Breakout", [], [("TXD", "TXD"), ("RXD", "RXD"), ("GND", "GND"), ("DTR", "DTR"),
                                      ("RTS", "RTS"), ("VCC", "VCC")], 20.32)
    s.place(ft, "A3", "FT232RL at 3.3 V, optional (W4 to J1)", 14, 44, {
        "TXD": "UART0_RX", "RXD": "UART0_TX", "GND": "GND", "DTR": "FT_DTR", "RTS": "FT_RTS"},
            notes="RTS is a side pad on common breakouts. VCC stays unconnected; J4 powers the PolyDye board")
    s.no_connect(ft, 14, 44, ["VCC"])
    s.place(R, "R1", "1K", 29, 54, {"1": "FT_DTR", "2": "IO0_BOOT"}, notes="In the adapter lead")
    s.place(R, "R2", "1K", 29, 57, {"1": "FT_RTS", "2": "EN"}, notes="In the adapter lead")

    main_l = [("J4.VBUS", "J4:VBUS"), ("J4.GND", "J4:GND"), None, ("J7.VBUS", "J7:VBUS"), ("J7.DP", "J7:D+"),
              ("J7.DN", "J7:D-"), ("J7.GND", "J7:GND"), None, ("J1.1", "J1.1:EN"), ("J1.2", "J1.2:RXD0"),
              ("J1.3", "J1.3:TXD0"), ("J1.4", "J1.4:IO0"), ("J1.5", "J1.5:GND")]
    main_r = [(f"J5.{i}", f"J5.{i}:{sig[str(i)]}") for i in range(1, 15)] + [
        None, ("J6.1", "J6.1:+16V"), ("J6.2", "J6.2:+9V"), ("J6.3", "J6.3:GND")]
    s.place(blk("PolyDye_Main_Board", main_l, main_r, 30.48), "A4", "PolyDye main board v1.19", 44, 10, {
        "J4.VBUS": "+5V_IN", "J4.GND": "GND", "J7.VBUS": "J7_VBUS", "J7.DP": "USB_DP", "J7.DN": "USB_DN",
        "J7.GND": "GND", "J1.1": "EN", "J1.2": "UART0_RX", "J1.3": "UART0_TX", "J1.4": "IO0_BOOT", "J1.5": "GND",
        **{f"J5.{i}": RIBBON[str(i)] for i in range(1, 15)}, "J6.1": "+16V", "J6.2": "+9V", "J6.3": "GND"},
            notes="Sheet PolyDye_Main. With this firmware J7 VBUS shows no path to the board's 5 V (B5); "
                  "a GPIO-switched path isn't ruled out")

    pads = [(f"{c}{i}" if c == "GND" else c, c) for i, (c, _side) in enumerate(CONTACTS)]
    hv = {c: ("GND" if c == "GND" else f"HV_{c}") for c in ("S3", "DCLK", "D1", "D2", "GND", "PWRA", "PWRB", "S5",
                                                             "D3", "CSYNC", "S1", "S4", "S2")}
    dau_l = [(f"H.{i}", f"H{i}:{sig[str(i)]}") for i in range(1, 15)] + [
        None, ("P16", "JST?:+16V"), ("P9", "JST?:+9V"), ("PG", "JST?:GND")]
    dau_r = [None if c in ("TS", "ID") else (f"F.{key}", f"{c}:FPC?") for key, c in pads]
    dau_out = {f"F.{key}": hv[c] for key, c in pads if c in hv}
    s.place(blk("PolyDye_Daughter_Board", dau_l, dau_r, 30.48), "A5", "PolyDye daughter board", 72, 10, {
        **{f"H.{i}": RIBBON[str(i)] for i in range(1, 15)}, "P16": "+16V", "P9": "+9V", "PG": "GND", **dau_out},
            notes="Sheet PolyDye_Daughter. Header pins = J5 pins (straight ribbon)", labels=set(dau_out))

    iface = blk("PolyDye_Interface_Board", [(f"F.{key}", f"FPC?:{c}") for key, c in pads],
                [(f"P.{key}", f"pogo:{c}") for key, c in pads], 30.48)
    pogo_out = {f"P.{key}": ("GND" if c == "GND" else f"PAD_{c}") for key, c in pads}
    s.place(iface, "A6", "Interface board", 100, 10, {**{f"F.{key}": hv[c] for key, c in pads if c in hv}, **pogo_out},
            notes="Sheet PolyDye_Interface. Passthrough. TS / ID: unused by the reference design; whether the "
                  "daughter FPC carries them is TBD", labels=set(pogo_out))
    s.no_connect(iface, 100, 10, [f"F.{key}" for key, c in pads if c in ("TS", "ID")])

    cart = box(LIB, "HP63_Cartridge_Pads", [(key, f"{c}({side})") for (key, c), (_c, side) in zip(pads, CONTACTS)],
               [], width=15.24, ref="A", hide_numbers=True)
    s.place(cart, "A7", "HP 63/302/123/803 pads", 128, 10,
            {key: ("GND" if c == "GND" else f"PAD_{c}") for key, c in pads},
            notes="Pad names and sides (L = 7-pad side, R = 9-pad side) from Sprite_tm's cartridge photo [REF]",
            labels=False)

    for i in range(1, 15):
        s.link(("A4", f"J5.{i}"), ("A5", f"H.{i}"))
    for a, b in (("J6.1", "P16"), ("J6.2", "P9"), ("J6.3", "PG")):
        s.link(("A4", a), ("A5", b))
    for key, c in pads:
        if c in hv:
            s.link(("A5", f"F.{key}"), ("A6", f"F.{key}"))
        s.link(("A6", f"P.{key}"), ("A7", key))

    s.text(52.5, 8.2, "W5: 14-way ribbon", size=1.3)
    s.text(52.5, 30.8, "W6: 3-wire JST lead, 'inverted' (daughter pin order TBD, C6)", size=1.3)
    s.text(80.5, 8.2, "W7: 16-way FFC", size=1.3)
    s.text(108.5, 8.2, "W8: pogo pins", size=1.3)
    s.text(5, 5.2, "Brett's setup: Ender 3 V2 with a Sprite extruder, Klipper on a Raspberry Pi 3 (MainsailOS)",
           size=1.8)
    s.text(135, 10, "PIN NAMES\n"
                    "  J5.8:D1 = connector pin : signal\n"
                    "  H8 = daughter header pin 8\n"
                    "  JST? = daughter JST pin, TBD (C6)\n"
                    "  FPC? = FPC pin number, TBD (C5, D1)\n"
                    "  (L), (R) = cartridge pad side:\n"
                    "    L has 7 pads, R has 9 pads\n\n"
                    "TS and ID pads: unused by the\n"
                    "reference design. Whether the\n"
                    "daughter FPC carries them is TBD.", size=1.3)

    s.text(5, 62, "CABLES\n"
                  "  W1  5.1 V USB-C supply -> main J4. The board's only power input.\n"
                  "  W2  Pi USB-A -> main J7 (USB-C): Klipper link ([mcu polydye], CDC if00) + pass data port (if02),\n"
                  "      VID:PID 303A:4002. With this firmware J7 VBUS shows no path to the board's 5 V (B5), so W2 does not\n"
                  "      power the board. A GPIO-switched path isn't ruled out; the stock firmware wasn't tested.\n"
                  "  W3  Pi USB-A -> Ender 3 V2 mainboard (STM32F103 via CH340): Klipper's main MCU.\n"
                  "  W4  FT232RL (3.3 V) -> main J1: TXD->J1.2, RXD->J1.3, GND->J1.5, DTR-1K->IO0, RTS-1K->EN,\n"
                  "      VCC not connected. Unplug it when J4 is off: it back-powers the ESP32 through RXD0.\n"
                  "  W5  main J5 -> daughter 2x7 header, 14-way ribbon, straight (pin n to pin n).\n"
                  "      On the PR #5 mount the run is ~243 mm at X min and 123 mm at X max (Brett's ribbon: 300 mm).\n"
                  "  W6  main J6 -> daughter JST, 3 wires (12.6 V, 7.6 V, GND), same run as W5.\n"
                  "  W7  daughter J1 -> interface board FPC, 16-way flat flex cable.\n"
                  "  W8  interface pogo pins -> cartridge pads (pressed on by the holder).", size=1.4)
    s.text(5, 77, "RAIL NAMES: '+16V' and '+9V' are the reference design's labels; PolyDye measures 12.6 V and 7.6 V "
                  "(B4).\nIO1 HIGH turns both boosts on. With them off, J6 still shows about 5 V through the "
                  "inductors (B3).", size=1.4)
    s.text(5, 81, "SAFETY: PWRA / PWRB (F3 = IO48, F5 = IO17) heat the nozzles. Keep them LOW from reset.\n"
                  "Bench work with the cartridge removed. Never flash or probe with a cartridge fitted.",
           size=1.8, color=RED)
    s.write(os.path.join(out_dir, "PolyDye_System.kicad_sch"))
    s.write_project(os.path.join(out_dir, "PolyDye_System.kicad_pro"))
    s.write_library(out_dir)
    return s


BUILDERS = (("main", main_board), ("daughter", daughter_board), ("interface", interface_board),
            ("system", system_sheet))


def generate(root):
    sheets = []
    for sub, fn in BUILDERS:
        os.makedirs(os.path.join(root, sub), exist_ok=True)
        sheets.append(fn(os.path.join(root, sub)))
    return sheets


if __name__ == "__main__":
    root = sys.argv[1] if len(sys.argv) > 1 else "."
    sheets = generate(root)
    for sh in sheets:
        print(f"== {sh.project}: {len(sh.nets)} nets")
        for net in sorted(sh.nets):
            print(f"  {net}: {', '.join(sh.nets[net])}")
