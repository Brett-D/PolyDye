"""Annotate the main-board back photo with the traced J5 pinout.

    python tools/annotate_j5.py photos/main_back.jpg images/main_J5_back_annotated.jpg   (from hardware/)
"""
import os
import sys
from PIL import Image, ImageDraw, ImageEnhance, ImageFont

SRC = sys.argv[1]
OUT = sys.argv[2]

CROP = (1235, 1100, 2520, 2310)   # in the original 3024 px wide photo; photos/ holds a smaller copy
SRC_W = 3024
W = 1400

im = Image.open(SRC)
k = im.width / SRC_W
im = im.crop(tuple(round(v * k) for v in CROP))
im = ImageEnhance.Contrast(im).enhance(1.4)
im = im.resize((W, int((CROP[3] - CROP[1]) * W / (CROP[2] - CROP[0]))), Image.LANCZOS).convert("RGB")
d = ImageDraw.Draw(im)
try:
    font = ImageFont.truetype("arialbd.ttf", 22)
    small = ImageFont.truetype("arialbd.ttf", 18)
    big = ImageFont.truetype("arialbd.ttf", 30)
except OSError:
    font = small = big = ImageFont.load_default()

# Coordinates were measured on a 1074 px wide preview of the crop; K rescales them.
K = W / 1074
# Pad centres in crop pixels. Right column = odd pins, left column = even pins (viewed from the back).
rows = [round(v * K) for v in (215, 310, 405, 500, 595, 690, 785)]
odd_x, even_x = round(840 * K), round(745 * K)
pin_sig = {
    1: "+3V3 (VCC)", 2: "D3", 3: "GND", 4: "D2", 5: "F5 (PWRB)", 6: "CSYNC", 7: "F3 (PWRA)",
    8: "D1", 9: "S4", 10: "S2", 11: "S1", 12: "S3", 13: "S5", 14: "DCLK",
}
pin_gpio = {2: 8, 4: 18, 5: 17, 6: 9, 7: 48, 8: 10, 9: 47, 10: 11, 11: 21, 12: 12, 13: 14, 14: 13}
medium = set()

def label(xy, text, fill, f=font, anchor="la"):
    x, y = xy
    bb = d.textbbox((x, y), text, font=f, anchor=anchor)
    d.rectangle((bb[0] - 4, bb[1] - 3, bb[2] + 4, bb[3] + 3), fill=(0, 0, 0))
    d.text((x, y), text, font=f, fill=fill, anchor=anchor)

for i, y in enumerate(rows):
    for pin, x in ((2 * i + 1, odd_x), (2 * i + 2, even_x)):
        col = (255, 220, 0) if pin in medium else (0, 255, 120)
        if pin in (1, 3):
            col = (255, 120, 120)
        d.ellipse((x - 34, y - 34, x + 34, y + 34), outline=col, width=4)
        d.text((x, y), str(pin), font=big, fill=(255, 255, 255), anchor="mm", stroke_width=3, stroke_fill=(0, 0, 0))
        if pin % 2:
            g = pin_gpio.get(pin)
            txt = f"{pin_sig[pin]}" + (f"  IO{g}" if g else "")
            label((x + 48, y), txt, col, anchor="lm")

vias = {
    2: (155, 302), 4: (115, 340), 5: (65, 380),
    6: (240, 428), 8: (240, 478), 10: (240, 522), 12: (240, 567), 14: (240, 612),
    13: (245, 655), 11: (245, 700), 9: (245, 745), 7: (245, 795),
}
vias = {p: (round(x * K), round(y * K)) for p, (x, y) in vias.items()}
for pin, (x, y) in vias.items():
    col = (255, 220, 0) if pin in medium else (0, 255, 120)
    d.ellipse((x - 14, y - 14, x + 14, y + 14), outline=col, width=4)
    if pin in medium:
        label((x - 4, y - 20), f"J5.{pin}: IO{pin_gpio[pin]} {pin_sig[pin]}", col, small, anchor="rb")
    else:
        label((x - 22, y), f"J5.{pin}  IO{pin_gpio[pin]} {pin_sig[pin]}", col, small, anchor="rm")

label((20, 1170), "PolyDye main board, BACK side, J5 (2x7 ribbon to daughter board)", (255, 255, 255), font)
label((20, 1205), "green = continuity-verified 2026-11-15 (all 14 pins)", (255, 255, 255), small)
label((20, 1235), "red = power: pin 1 = +3V3 (3.3 V measured), pin 3 = GND (both verified)", (255, 255, 255), small)
im.save(OUT, quality=88, subsampling=0, optimize=True)   # the JPEG options; PNG ignores them
print("saved", OUT, im.size)

