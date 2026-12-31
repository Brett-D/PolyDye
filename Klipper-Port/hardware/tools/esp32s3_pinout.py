"""Draw an ESP32-S3-WROOM-1 pad map (top view) annotated with PolyDye pin usage."""
import sys
from PIL import Image, ImageDraw, ImageFont

OUT = sys.argv[1]

CART, SD, USB, PWR, MISC, NOUSE, PSRAM = "cart", "sd", "usb", "pwr", "misc", "nouse", "psram"
COL = {
    CART: (0, 150, 70), SD: (30, 100, 220), USB: (140, 60, 200), PWR: (200, 30, 30),
    MISC: (215, 120, 0), NOUSE: (140, 140, 140), PSRAM: (110, 80, 50),
}
# pad: (pin name, PolyDye use, category)
PADS = {
    1: ("GND", "GND", PWR), 2: ("3V3", "+3V3 -> J5.1", PWR), 3: ("EN", "Reset (EN) -> J1.1", MISC),
    4: ("IO4", "SD D2", SD), 5: ("IO5", "SD D3", SD), 6: ("IO6", "SD D0", SD), 7: ("IO7", "SD D1", SD),
    8: ("IO15", "SD CLK", SD), 9: ("IO16", "SD CMD", SD), 10: ("IO17", "F5 PWRB fire -> J5.5", CART),
    11: ("IO18", "D2 -> J5.4", CART), 12: ("IO8", "D3 -> J5.2", CART), 13: ("IO19", "USB D- (J7)", USB),
    14: ("IO20", "USB D+ (J7)", USB),
    15: ("IO3", "unused", NOUSE), 16: ("IO46", "unused", NOUSE), 17: ("IO9", "CSYNC -> J5.6", CART),
    18: ("IO10", "D1 -> J5.8", CART), 19: ("IO11", "S2 -> J5.10", CART), 20: ("IO12", "S3 -> J5.12", CART),
    21: ("IO13", "DCLK -> J5.14", CART), 22: ("IO14", "S5 -> J5.13", CART), 23: ("IO21", "S1 -> J5.11", CART),
    24: ("IO47", "S4 -> J5.9", CART), 25: ("IO48", "F3 PWRA fire -> J5.7", CART), 26: ("IO45", "unused", NOUSE),
    27: ("IO0", "BOOT strap -> J1.4", MISC), 28: ("IO35", "PSRAM - do not use", PSRAM),
    29: ("IO36", "PSRAM - do not use", PSRAM), 30: ("IO37", "PSRAM - do not use", PSRAM),
    31: ("IO38", "LED? (output)", MISC), 32: ("IO39", "SD card detect? (input)", MISC),
    33: ("IO40", "LED? (output)", MISC), 34: ("IO41", "unused", NOUSE), 35: ("IO42", "unused", NOUSE),
    36: ("RXD0", "UART0 RX -> J1.2", MISC), 37: ("TXD0", "UART0 TX -> J1.3", MISC), 38: ("IO2", "unused", NOUSE),
    39: ("IO1", "BOOST_EN? (high at boot)", MISC), 40: ("GND", "GND", PWR),
}


def font(size, bold=False):
    for name in (("arialbd.ttf" if bold else "arial.ttf"), "DejaVuSans.ttf"):
        try:
            return ImageFont.truetype(name, size)
        except OSError:
            pass
    return ImageFont.load_default()


F_NUM, F_NAME, F_USE = font(19, True), font(21, True), font(20)
F_TITLE, F_SUB, F_MOD = font(34, True), font(20), font(30, True)

W, H = 1900, 1900
img = Image.new("RGB", (W, H), "white")
d = ImageDraw.Draw(img)

mx0, mx1 = 620, 1280          # module body
my0, my1 = 200, 1330
ant_bottom = 450
pitch = 56
pad_w, pad_h = 54, 36

d.rectangle((mx0, my0, mx1, my1), fill=(235, 235, 235), outline=(60, 60, 60), width=4)
d.rectangle((mx0 + 4, my0 + 4, mx1 - 4, ant_bottom), fill=(205, 225, 245))
d.text(((mx0 + mx1) / 2, (my0 + ant_bottom) / 2), "ANTENNA\n(keep-out)", font=F_MOD, fill=(60, 90, 130),
       anchor="mm", align="center")
d.rectangle((mx0 + 60, ant_bottom + 30, mx1 - 60, my1 - 110), fill=(200, 200, 200), outline=(120, 120, 120),
            width=2)
d.text(((mx0 + mx1) / 2, ant_bottom + 120), "ESP32-S3-WROOM-1\nN8R8 (MCN8R8)\nTOP VIEW", font=F_MOD,
       fill=(40, 40, 40), anchor="mm", align="center")

ep = ((mx0 + mx1) / 2, 980)
d.rectangle((ep[0] - 110, ep[1] - 110, ep[0] + 110, ep[1] + 110), fill=(250, 220, 220), outline=COL[PWR], width=3)
d.text(ep, "41\nGND\n(center pad)", font=F_NAME, fill=COL[PWR], anchor="mm", align="center")


def pad_box(cx, cy, vertical, cat):
    w, h = (pad_h, pad_w) if vertical else (pad_w, pad_h)
    d.rectangle((cx - w / 2, cy - h / 2, cx + w / 2, cy + h / 2), fill=COL[cat], outline=(30, 30, 30), width=2)


def label_text(pin):
    name, use, _ = PADS[pin]
    return name, use


side_y0 = ant_bottom + 40
for i, pin in enumerate(range(1, 15)):
    cy = side_y0 + i * pitch
    cat = PADS[pin][2]
    pad_box(mx0, cy, False, cat)
    d.text((mx0, cy), str(pin), font=F_NUM, fill="white", anchor="mm")
    name, use = label_text(pin)
    d.text((mx0 - 40, cy), f"{name}", font=F_NAME, fill=COL[cat], anchor="rm")
    d.text((mx0 - 120, cy), use, font=F_USE, fill=(30, 30, 30), anchor="rm")

for i, pin in enumerate(range(40, 26, -1)):
    cy = side_y0 + i * pitch
    cat = PADS[pin][2]
    pad_box(mx1, cy, False, cat)
    d.text((mx1, cy), str(pin), font=F_NUM, fill="white", anchor="mm")
    name, use = label_text(pin)
    d.text((mx1 + 40, cy), name, font=F_NAME, fill=COL[cat], anchor="lm")
    d.text((mx1 + 115, cy), use, font=F_USE, fill=(30, 30, 30), anchor="lm")

bot_pitch = 52
bx0 = (mx0 + mx1) / 2 - 5.5 * bot_pitch
for i, pin in enumerate(range(15, 27)):
    cx = bx0 + i * bot_pitch
    cat = PADS[pin][2]
    pad_box(cx, my1, True, cat)
    d.text((cx, my1), str(pin), font=F_NUM, fill="white", anchor="mm")
    name, use = label_text(pin)
    txt = Image.new("RGBA", (520, 40), (255, 255, 255, 0))
    td = ImageDraw.Draw(txt)
    td.text((0, 20), name, font=F_NAME, fill=COL[cat], anchor="lm")
    td.text((78, 20), use, font=F_USE, fill=(30, 30, 30), anchor="lm")
    rot = txt.rotate(-90, expand=True)
    img.paste(rot, (int(cx - 20), my1 + 40), rot)

d.text((W / 2, 40), "ESP32-S3-WROOM-1 pad numbers + PolyDye usage", font=F_TITLE, fill="black", anchor="mt")
d.text((W / 2, 90), "Top view, oriented as on the PolyDye main board (antenna toward top edge / USB-C J4, "
                    "SD slot on the left).", font=F_SUB, fill=(60, 60, 60), anchor="mt")
d.text((W / 2, 120), "Pads 1-14 down the left side, 15-26 along the bottom (left to right), 27-40 up the right side. "
                     "Not to scale.", font=F_SUB, fill=(60, 60, 60), anchor="mt")

legend = [(CART, "Cartridge bus -> J5 (from firmware)"), (SD, "SD card (4-bit SDMMC)"), (USB, "USB host to printer"),
          (MISC, "Misc / to verify (?)"), (PWR, "Power"), (PSRAM, "Used by internal PSRAM"), (NOUSE, "Not used")]
lx, ly = 60, 1880 - 40 * len(legend)
for i, (cat, txt) in enumerate(legend):
    y = ly + i * 40
    d.rectangle((lx, y - 13, lx + 40, y + 13), fill=COL[cat], outline=(30, 30, 30))
    d.text((lx + 55, y), txt, font=F_USE, fill=(30, 30, 30), anchor="lm")
d.text((W - 60, H - 40), "Source: Espressif datasheet Table 3-1 + PolyDye firmware.bin analysis",
       font=F_SUB, fill=(90, 90, 90), anchor="rm")

img.save(OUT)
print("saved", OUT, img.size)
