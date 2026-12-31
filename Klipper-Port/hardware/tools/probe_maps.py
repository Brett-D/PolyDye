"""Draw probe maps on the PolyDye board photos.

Coordinates are pixel positions in the original full-resolution photos (measured with grid
overlays). The photos in photos/ were later scaled down to 2000 px; load() rescales, so the maps keep
their size and layout. Everything is drawn from these tables so corrections are one-line edits.
The committed maps were drawn from the full-resolution photos (git history); a re-run from the smaller
photos draws the same labels on a softer photo.
Usage (from hardware/): python tools/probe_maps.py photos images
"""
import os
import sys
from PIL import Image, ImageDraw, ImageEnhance, ImageFont

ATT, OUT = sys.argv[1], sys.argv[2]
MAIN_FRONT = "main_front.jpg"
DAU_FRONT = "daughter_front.jpg"
DAU_BACK = "daughter_back.jpg"
ORIG_W = {MAIN_FRONT: 3072, DAU_FRONT: 3024, DAU_BACK: 3024}   # width the coordinates below refer to


def font(sz, bold=True):
    try:
        return ImageFont.truetype("arialbd.ttf" if bold else "arial.ttf", sz)
    except OSError:
        return ImageFont.load_default()


def load(name, box, scale, contrast=1.25):
    im = Image.open(os.path.join(ATT, name)).convert("RGB")
    k = im.width / ORIG_W[name]
    im = im.crop(tuple(round(v * k) for v in box))
    im = ImageEnhance.Contrast(im).enhance(contrast)
    im = im.resize((round((box[2] - box[0]) * scale), round((box[3] - box[1]) * scale)), Image.LANCZOS)
    return im


def save(img, name):
    img.save(os.path.join(OUT, name), quality=88, subsampling=0, optimize=True, progressive=True)
    print("saved", name, img.size)


class Canvas:
    def __init__(self, img, box, scale):
        self.img, self.x0, self.y0, self.s = img, box[0], box[1], scale
        self.d = ImageDraw.Draw(img, "RGBA")

    def p(self, xy):
        return ((xy[0] - self.x0) * self.s, (xy[1] - self.y0) * self.s)

    def dot(self, xy, r, col, width=4):
        x, y = self.p(xy)
        self.d.ellipse((x - r, y - r, x + r, y + r), outline=col, width=width)

    def text(self, xy, s, col, f, anchor="mm", bg=(0, 0, 0, 200), raw=False, pad=4):
        x, y = xy if raw else self.p(xy)
        bb = self.d.textbbox((x, y), s, font=f, anchor=anchor)
        self.d.rectangle((bb[0] - pad, bb[1] - pad, bb[2] + pad, bb[3] + pad), fill=bg)
        self.d.text((x, y), s, font=f, fill=col, anchor=anchor)

    def line(self, a, b, col, w=5, raw=False):
        pa = a if raw else self.p(a)
        pb = b if raw else self.p(b)
        self.d.line((pa, pb), fill=col + (230,), width=w)


# ---------------------------------------------------------------- main board
PAD_L = dict(zip(range(1, 15), [(1018, y) for y in
             (685, 722, 761, 799, 838, 876, 914, 951, 989, 1026, 1064, 1101, 1139, 1177)]))
PAD_B = dict(zip(range(15, 27), [(x, 1240) for x in
             (1075, 1113, 1151, 1191, 1230, 1267, 1306, 1346, 1385, 1424, 1462, 1501)]))
PAD_R = dict(zip(range(40, 26, -1), [(1580, y) for y in
             (687, 725, 765, 802, 845, 884, 922, 961, 1000, 1040, 1077, 1117, 1156, 1195)]))
PAD = {**PAD_L, **PAD_B, **PAD_R}
PAD_NAME = {1: "GND", 2: "3V3", 3: "EN", 4: "IO4", 5: "IO5", 6: "IO6", 7: "IO7", 8: "IO15", 9: "IO16",
            10: "IO17", 11: "IO18", 12: "IO8", 13: "IO19", 14: "IO20", 15: "IO3", 16: "IO46", 17: "IO9",
            18: "IO10", 19: "IO11", 20: "IO12", 21: "IO13", 22: "IO14", 23: "IO21", 24: "IO47", 25: "IO48",
            26: "IO45", 27: "IO0", 28: "IO35", 29: "IO36", 30: "IO37", 31: "IO38", 32: "IO39", 33: "IO40",
            34: "IO41", 35: "IO42", 36: "RXD0", 37: "TXD0", 38: "IO2", 39: "IO1", 40: "GND"}
PAD_USE = {3: "reset", 4: "SD D2", 5: "SD D3", 6: "SD D0", 7: "SD D1", 8: "SD CLK", 9: "SD CMD",
           13: "USB D-", 14: "USB D+", 27: "BOOT", 31: "LED?", 32: "SD detect?", 33: "LED?",
           36: "UART RX", 37: "UART TX", 39: "BOOST_EN?", 28: "PSRAM", 29: "PSRAM", 30: "PSRAM"}

J5_ODD = dict(zip((1, 3, 5, 7, 9, 11, 13), [(x, 1724) for x in (963, 1045, 1130, 1215, 1300, 1387, 1473)]))
J5_EVEN = dict(zip((2, 4, 6, 8, 10, 12, 14), [(x, 1641) for x in (963, 1049, 1135, 1218, 1303, 1389, 1475)]))
J5 = {**J5_ODD, **J5_EVEN}
# J5 pin -> (signal, module pad, colour)
J5_MAP = {
    1: ("+3V3", 2, (255, 60, 60)), 3: ("GND", 1, (170, 170, 170)),
    2: ("D3", 12, (0, 200, 255)), 4: ("D2", 11, (80, 140, 255)), 5: ("F5 fire B", 10, (255, 0, 200)),
    6: ("CSYNC", 17, (255, 220, 0)), 7: ("F3 fire A", 25, (255, 120, 0)), 8: ("D1", 18, (0, 255, 120)),
    9: ("S4", 24, (180, 255, 0)), 10: ("S2", 19, (255, 160, 200)), 11: ("S1", 23, (0, 255, 255)),
    12: ("S3", 20, (200, 120, 255)), 13: ("S5", 22, (255, 255, 140)), 14: ("DCLK", 21, (120, 255, 200)),
}

J1 = dict(zip((5, 4, 3, 2, 1), [(1932, y) for y in (417, 508, 596, 685, 776)]))
J6 = {1: (2186, 1720), 2: (2273, 1723), 3: (2360, 1724)}
TPS = {"TP1": (2240, 943), "TP3": (2098, 1227)}


def main_detail():
    box, s = (640, 560, 1960, 1990), 1.5
    img = load(MAIN_FRONT, box, s)
    c = Canvas(img, box, s)
    big, mid, sml = font(30), font(24), font(19)

    for jp, (sig, pad, col) in J5_MAP.items():
        if jp in (1, 3):
            continue
        c.line(PAD[pad], J5[jp], col, w=5)
    for pad, xy in PAD.items():
        jp = next((k for k, v in J5_MAP.items() if v[1] == pad and k not in (1, 3)), None)
        col = J5_MAP[jp][2] if jp else ((255, 80, 80) if pad in (1, 2, 40) else (230, 230, 230))
        c.dot(xy, 15, col, 3)
        x, y = c.p(xy)
        name = PAD_NAME[pad]
        use = PAD_USE.get(pad, "")
        if pad <= 14:
            tag = f"{pad} {name}" + (f"  {use}" if use else "") + (f"  -> J5.{jp} {J5_MAP[jp][0]}" if jp else "")
            c.text((x - 26, y), tag, col, sml, anchor="rm", raw=True, pad=2)
        elif pad <= 26:
            tag = f"{pad} {name}" + (f" J5.{jp}" if jp else "")
            lab = Image.new("RGBA", (260, 30), (0, 0, 0, 0))
            ld = ImageDraw.Draw(lab)
            bb = ld.textbbox((4, 15), tag, font=sml, anchor="lm")
            ld.rectangle((bb[0] - 2, bb[1] - 2, bb[2] + 2, bb[3] + 2), fill=(0, 0, 0, 210))
            ld.text((4, 15), tag, font=sml, fill=col, anchor="lm")
            rot = lab.rotate(90, expand=True)
            img.paste(rot, (int(x - 15), int(y - 26 - 260)), rot)
        else:
            tag = f"{pad} {name}" + (f"  {use}" if use else "")
            c.text((x + 26, y), tag, col, sml, anchor="lm", raw=True, pad=2)

    for jp, xy in J5.items():
        sig, pad, col = J5_MAP[jp]
        c.dot(xy, 26, col, 5)
        c.text(xy, str(jp), (255, 255, 255), mid, bg=(0, 0, 0, 170), pad=1)
    for col_i, (odd, even) in enumerate(zip(sorted(J5_ODD), sorted(J5_EVEN))):
        x, _ = c.p(J5_ODD[odd])
        for k, jp in enumerate((even, odd)):
            sig, pad, colr = J5_MAP[jp]
            t = f"J5.{jp} {sig} = pad {pad}"
            lab = Image.new("RGBA", (330, 30), (0, 0, 0, 0))
            ld = ImageDraw.Draw(lab)
            bb = ld.textbbox((4, 15), t, font=sml, anchor="lm")
            ld.rectangle((bb[0] - 2, bb[1] - 2, bb[2] + 2, bb[3] + 2), fill=(0, 0, 0, 220))
            ld.text((4, 15), t, font=sml, fill=colr, anchor="lm")
            rot = lab.rotate(90, expand=True)
            img.paste(rot, (int(x - 32 + k * 34), int(c.p((0, 1724))[1] + 40)), rot)

    c.text((20, 20), "MAIN BOARD (component side) - J5 ribbon header to ESP32 pads", (255, 255, 255), big,
           anchor="la", raw=True)
    c.text((20, 64), "Meter on continuity, board unpowered. Each coloured line = one beep test (A1-A6).",
           (255, 255, 255), mid, anchor="la", raw=True)
    c.text((20, 100), "J5 pin 1 = '+' corner (bottom-left). Bottom row = odd pins, top row = even pins.",
           (255, 255, 255), mid, anchor="la", raw=True)
    c.text((20, 136), "Probe the module pads where they stick out past the metal can.",
           (255, 255, 255), mid, anchor="la", raw=True)
    save(img, "probe_main_J5_to_ESP32.jpg")


def main_overview():
    box, s = (150, 230, 2900, 2060), 0.9
    img = load(MAIN_FRONT, box, s)
    c = Canvas(img, box, s)
    big, mid, sml = font(30), font(24), font(20)
    for pad in (3, 27, 36, 37, 39, 31, 32, 33, 13, 14, 2, 1):
        xy = PAD[pad]
        c.dot(xy, 12, (255, 200, 0), 3)
    callouts = [
        (PAD[39], (1620, 870), "pad 39 IO1 (BOOST_EN?) - A7/B4"),
        (PAD[37], (1620, 915), "pad 37 TXD0 - A11"),
        (PAD[36], (1620, 960), "pad 36 RXD0 - A11"),
        (PAD[33], (1690, 1300), "pad 33 IO40 (LED?) - A8"),
        (PAD[32], (1690, 1345), "pad 32 IO39 (SD detect?) - A9"),
        (PAD[31], (1690, 1390), "pad 31 IO38 (LED?) - A8"),
        (PAD[27], (1690, 1435), "pad 27 IO0 (BOOT) - A10/A11"),
        (PAD[3], (560, 560), "pad 3 EN (reset) - A10/A11"),
        (PAD[2], (560, 510), "pad 2 3V3 - A6/B1"),
        (PAD[1], (560, 460), "pad 1 GND"),
        (PAD[13], (560, 1300), "pad 13 USB D- - A12"),
        (PAD[14], (560, 1345), "pad 14 USB D+ - A12"),
    ]
    for src, dst, t in callouts:
        c.line(src, dst, (255, 200, 0), w=3)
        anchor = "lm" if dst[0] > src[0] else "rm"
        c.text(dst, t, (255, 220, 60), sml, anchor=anchor)
    J1_FUNC = {1: "EN", 2: "RXD0", 3: "TXD0", 4: "IO0/BOOT", 5: "GND"}
    for p, xy in J1.items():
        c.dot(xy, 22, (0, 255, 160), 4)
        c.text((xy[0] + 40, xy[1]), f"J1.{p} {J1_FUNC[p]}", (0, 255, 160), sml, anchor="lm")
    c.text((1900, 315), "J1 = programming / UART header (verified)", (0, 255, 160), sml, anchor="rm")
    for p, xy in J6.items():
        c.dot(xy, 22, (255, 90, 255), 4)
        c.text((xy[0], xy[1] - 55), str(p), (255, 90, 255), mid)
    c.text((2270, 1890), "J6 JST (pin 1 = left, sq pad): measure 16V / 9V / GND (B3)", (255, 90, 255), sml)
    for n, xy in TPS.items():
        c.dot(xy, 26, (255, 60, 60), 5)
        c.text((xy[0] + 50, xy[1] + 40), f"{n} (B2)", (255, 90, 90), mid, anchor="lm")
    c.text((2050, 1100), "U6 3V3 reg?", (255, 255, 255), sml, anchor="mm")
    c.text((2550, 600), "boost #1 (16V?)", (255, 255, 255), sml)
    c.text((2550, 1300), "boost #2 (9V?)", (255, 255, 255), sml)
    c.text((2270, 330), "J4 USB-C power in", (255, 255, 255), sml)
    c.text((330, 1620), "J7 USB-C to printer (B5: check VBUS first)", (255, 255, 255), sml, anchor="lm")
    c.text((1220, 1880), "J5 -> daughter board (see J5 detail image)", (255, 255, 255), sml)
    c.text((1720, 1780), "tact switch: EN or IO0? (A10)", (255, 255, 255), sml)
    c.text((20, 20), "MAIN BOARD overview - probe points for checklist sections A and B", (255, 255, 255), big,
           anchor="la", raw=True)
    save(img, "probe_main_overview.jpg")


# ---------------------------------------------------------------- daughter board
CD_FUNC = {1: "VCC 3V3", 2: "Aout", 3: "Ain", 4: "Bout", 5: "Bin", 6: "Cout", 7: "Cin", 8: "VSS GND",
           9: "Din", 10: "Dout", 11: "Ein", 12: "Eout", 13: "MODE", 14: "Fin", 15: "Fout", 16: "VDD 9/16V"}


def chip(left_x, left_ys, right_x, right_ys):
    pins = {}
    for i, y in enumerate(left_ys):
        pins[9 + i] = (left_x, y)
    for i, y in enumerate(right_ys):
        pins[8 - i] = (right_x, y)
    return pins


CHIP_L = chip(1205, (1374, 1450, 1527, 1607, 1687, 1767, 1847, 1927),
              1548, (1383, 1463, 1543, 1623, 1703, 1783, 1866, 1943))
CHIP_R = chip(1828, (1387, 1467, 1547, 1627, 1707, 1787, 1867, 1950),
              2172, (1406, 1486, 1566, 1646, 1723, 1800, 1877, 1963))
FETS = {"Q4 AO3401 (PWRB)": (1310, 769), "Q6 AO3400 (F5 gate)": (1527, 979),
        "Q5? AO3400 (F3 gate)": (1761, 769), "Q3? AO3401 (PWRA)": (1963, 987)}
DJST_F = {1: (2370, 2725), 2: (2368, 2910), 3: (2366, 3092)}

HDR_ROWS = (2510, 2342, 2182, 2014, 1858, 1683, 1520)
HDR = {}
for r, y in enumerate(HDR_ROWS):
    HDR[2 * r + 1] = (2115, y)
    HDR[2 * r + 2] = (2268, y)
DJST_B = {1: (700, 2675), 2: (699, 2830), 3: (692, 2998)}


def daughter():
    fbox, fs = (545, 600, 2600, 3150), 0.75
    bbox, bs = (560, 760, 2480, 3280), 0.8
    f_img = load(DAU_FRONT, fbox, fs)
    b_img = load(DAU_BACK, bbox, bs)
    fc, bc = Canvas(f_img, fbox, fs), Canvas(b_img, bbox, bs)
    big, mid, sml = font(28), font(20), font(16)

    for name, pins in (("left chip", CHIP_L), ("right chip", CHIP_R)):
        for p, xy in pins.items():
            col = (255, 80, 80) if p in (1, 8, 16) else ((0, 255, 160) if p in (3, 5, 7, 9, 11, 14) else
                                                        ((255, 220, 0) if p != 13 else (200, 200, 200)))
            fc.dot(xy, 13, col, 3)
            x, y = fc.p(xy)
            if p >= 9:
                fc.text((x - 18, y), f"{p} {CD_FUNC[p]}", col, sml, anchor="rm", raw=True, pad=2)
            else:
                fc.text((x + 18, y), f"{p} {CD_FUNC[p]}", col, sml, anchor="lm", raw=True, pad=2)
    fc.text(((CHIP_L[9][0] + CHIP_L[8][0]) / 2, 1290), "CD4504 'U1'", (255, 255, 255), mid)
    fc.text(((CHIP_R[9][0] + CHIP_R[8][0]) / 2, 1290), "CD4504 'U2'", (255, 255, 255), mid)
    for n, xy in FETS.items():
        fc.dot(xy, 34, (255, 140, 0), 4)
        fc.text((xy[0], xy[1] + 70), n, (255, 170, 60), sml)
    for p, xy in DJST_F.items():
        fc.dot(xy, 18, (255, 90, 255), 4)
        fc.text((xy[0] - 40, xy[1]), f"JST {p}", (255, 90, 255), mid, anchor="rm")
    fc.text((1530, 2380), "J1 FPC -> interface board (pin order TBD, C5)", (255, 255, 255), mid)
    fc.text((700, 2470), "header (probe it on\nthe BACK side ->)", (255, 255, 255), mid)
    fc.text((20, 20), "DAUGHTER - component side", (255, 255, 255), big, anchor="la", raw=True)
    fc.text((20, 58), "green = inputs (from J5)  yellow = HV outputs (to cartridge)  red = power", (255, 255, 255),
            sml, anchor="la", raw=True)
    fc.text((20, 84), "CD4504 pin 1 = corner next to the printed 'o'. Gate of each AO3400 has a 10K to GND.",
            (255, 255, 255), sml, anchor="la", raw=True)

    for p, xy in HDR.items():
        sig = J5_MAP[p][0]
        col = J5_MAP[p][2]
        bc.dot(xy, 30, col, 4)
        bc.text(xy, str(p), (255, 255, 255), mid, bg=(0, 0, 0, 160), pad=1)
        x, y = bc.p(xy)
        if p % 2:
            bc.text((x - 40, y), f"{p} {sig}", col, mid, anchor="rm", raw=True)
        else:
            bc.text((x + 40, y), f"{p} {sig}", col, mid, anchor="lm", raw=True)
    for p, xy in DJST_B.items():
        bc.dot(xy, 26, (255, 90, 255), 4)
        bc.text((xy[0] + 50, xy[1]), f"JST {p}" + (" (sq)" if p == 1 else ""), (255, 90, 255), mid, anchor="lm")
    bc.text((20, 20), "DAUGHTER - back side (mirror image)", (255, 255, 255), big, anchor="la", raw=True)
    bc.text((20, 58), "Header pin 1 = square pad. Signals assume a straight ribbon from main J5.",
            (255, 255, 255), sml, anchor="la", raw=True)

    tests = [
        "C1  header 8 / 4 / 6 / 2  ->  pins 5 / 7 / 9 / 11 of ONE CD4504 (= the 9 V chip)",
        "C2  header 13 / 11 / 9 / 10 / 12 / 14  ->  pins 3 / 5 / 7 / 9 / 11 / 14 of the OTHER CD4504 (16 V chip)",
        "C3  header 7 -> gate of an AO3400 (Q5?);  header 5 -> gate of the other AO3400 (Q6)",
        "C4  JST 1/2/3 -> pin 16 of each CD4504 (tells you which JST pin is 9 V and which is 16 V)",
        "C5  each CD4504 output (yellow) and each AO3401 drain -> FPC J1 pin number",
        "Also: header 1 -> pin 1 of both CD4504 (3V3);  header 3 -> pin 8 of both (GND)",
    ]
    W = f_img.size[0] + b_img.size[0] + 30
    Ht = max(f_img.size[1], b_img.size[1])
    out = Image.new("RGB", (W, Ht + 40 + 34 * len(tests) + 20), (20, 20, 20))
    out.paste(f_img, (0, 0))
    out.paste(b_img, (f_img.size[0] + 30, 0))
    d = ImageDraw.Draw(out)
    for i, t in enumerate(tests):
        d.text((20, Ht + 30 + i * 34), t, font=font(22), fill=(255, 255, 255))
    save(out, "probe_daughter.jpg")


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    main_detail()
    main_overview()
    daughter()
