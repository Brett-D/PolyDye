"""Wiring diagram: Arduino Uno as a timing/capture probe on the PolyDye main board J5 header."""
import sys
from PIL import Image, ImageDraw, ImageFont

OUT = sys.argv[1]


def font(sz, bold=True):
    try:
        return ImageFont.truetype("arialbd.ttf" if bold else "arial.ttf", sz)
    except OSError:
        return ImageFont.load_default()


F_T, F_H, F_B, F_S = font(34), font(24), font(21), font(18, False)
W, H = 1900, 1350
img = Image.new("RGB", (W, H), "white")
d = ImageDraw.Draw(img)

d.text((W / 2, 25), "Arduino Uno probe -> PolyDye main board J5 (phase 2 timing + capture)", font=F_T,
       fill="black", anchor="mt")
d.text((W / 2, 72), "Ribbon cable UNPLUGGED from J5. Every probe wire goes through a 1 kOhm resistor "
                    "(470 Ohm - 4.7 kOhm is fine).", font=F_B, fill=(180, 0, 0), anchor="mt")

# Uno block
ux0, uy0, ux1, uy1 = 70, 150, 430, 1020
d.rounded_rectangle((ux0, uy0, ux1, uy1), 18, fill=(0, 110, 140), outline="black", width=3)
d.text(((ux0 + ux1) / 2, uy0 + 30), "Arduino Uno", font=F_H, fill="white", anchor="mm")
d.text(((ux0 + ux1) / 2, uy0 + 60), "USB to PC only", font=F_S, fill="white", anchor="mm")

rows = [
    ("D2", "J5.8  D1  (IO10)", "J5.10 S2 (IO11)", (0, 160, 90)),
    ("D3", "J5.4  D2  (IO18)", "J5.12 S3 (IO12)", (60, 110, 230)),
    ("D4", "J5.2  D3  (IO8)", "J5.9  S4 (IO47)", (0, 170, 210)),
    ("D5", "J5.6  CSYNC (IO9)", "J5.13 S5 (IO14)", (200, 150, 0)),
    ("D6", "J5.14 DCLK (IO13)", "same", (0, 150, 120)),
    ("D7", "J5.11 S1  (IO21)", "same", (0, 160, 190)),
    ("D8", "J5.7  F3 (IO48)  [timer]", "J5.5 F5 / J5.6 CSYNC / J5.14 DCLK", (230, 100, 0)),
    ("GND", "J5.3  GND", "same", (60, 60, 60)),
]
y0, dy = 240, 92
for i, (pin, s1, s2, col) in enumerate(rows):
    y = y0 + i * dy
    d.rectangle((ux1 - 70, y - 18, ux1, y + 18), fill="white", outline="black", width=2)
    d.text((ux1 - 35, y), pin, font=F_B, fill="black", anchor="mm")
    d.line((ux1, y, 560, y), fill=col, width=5)
    if pin != "GND":
        d.rectangle((560, y - 14, 660, y + 14), fill=(235, 220, 190), outline="black", width=2)
        d.text((610, y), "1k", font=F_S, fill="black", anchor="mm")
        d.line((660, y, 800, y), fill=col, width=5)
    else:
        d.line((560, y, 800, y), fill=col, width=5)
        d.text((610, y - 16), "direct", font=F_S, fill="black", anchor="mb")
    d.ellipse((794, y - 7, 808, y + 7), fill=col)
    d.text((825, y), s1, font=F_B, fill=col, anchor="lm")
    d.text((1265, y), s2, font=F_S if s2 == "same" else F_B, fill=col, anchor="lm")

d.text((825, 185), "Capture set 1", font=F_H, fill="black", anchor="lm")
d.text((1265, 185), "Capture set 2 (move wires)", font=F_H, fill="black", anchor="lm")
d.line((815, 205, 1850, 205), fill=(150, 150, 150), width=2)

for i, t in enumerate(["5V  - DO NOT CONNECT", "3V3 - DO NOT CONNECT", "VIN - DO NOT CONNECT"]):
    y = 940 + i * 26
    d.text((ux0 + 20, y), t, font=F_S, fill=(255, 210, 210), anchor="lm")

# J5 inset
jx, jy = 1420, 1000
d.text((jx + 150, jy - 25), "Main board J5 (as seen on the component side)", font=F_B, fill="black", anchor="mm")
pitch = 52
even = [2, 4, 6, 8, 10, 12, 14]
odd = [1, 3, 5, 7, 9, 11, 13]
d.rectangle((jx - 40, jy + 5, jx + 6 * pitch + 40, jy + 130), outline="black", width=2, fill=(30, 30, 30))
for k in range(7):
    for row, pins in ((0, even), (1, odd)):
        x, y = jx + k * pitch, jy + 40 + row * 56
        p = pins[k]
        col = (255, 80, 80) if p == 1 else ((255, 200, 0) if p in (5, 7) else (220, 220, 220))
        d.rectangle((x - 16, y - 16, x + 16, y + 16), fill=col)
        d.text((x, y), str(p), font=F_S, fill="black", anchor="mm")
d.text((jx - 55, jy + 96), "+", font=F_H, fill="white", anchor="mm")
d.text((jx + 150, jy + 158), "pin 1 = '+' corner (red): +3V3, NEVER connect.  Yellow = F5/F3 fire lines.",
       font=F_S, fill="black", anchor="mm")

notes = [
    "Order of work:",
    "1. Upload the PROBE sketch to the Uno FIRST (the old boot-helper sketch pulls D4/D5 low).",
    "2. Unplug the ribbon from J5. Keep the FT232 on J1 as it is now.",
    "3. Wire GND first, then the 1 kOhm leads. Uno pins stay as plain INPUTs in the probe sketch.",
    "4. The ESP32 runs 'slow' (capture) or 'live' (timing) mode only when the firmware session asks.",
    "Uno reads 3.3 V as HIGH (marginal, normally fine). Use female jumpers on J5 pins; no clips near pin 1.",
]
for i, t in enumerate(notes):
    d.text((70, 1060 + i * 34), t, font=F_B if i == 0 else F_S, fill="black")

img.save(OUT)
print("saved", OUT, img.size)
