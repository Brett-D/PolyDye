"""Diagram: multimeter check of the daughter board's two CD4504 level shifters (phase 2 bench).

    python daughter_meter_test.py <repo>/hardware/images/daughter_meter_test.png
"""
import os
import sys

from PIL import Image, ImageDraw, ImageFont

OUT = sys.argv[1]
HERE = os.path.dirname(os.path.abspath(__file__))
PHOTO = os.path.join(HERE, "..", "photos", "daughter_front.jpg")


def font(sz, bold=True):
    try:
        return ImageFont.truetype("arialbd.ttf" if bold else "arial.ttf", sz)
    except OSError:
        return ImageFont.load_default()


F_T, F_H, F_B, F_S, F_P = font(34), font(24), font(20), font(18, False), font(16)
W, H = 2300, 1500
img = Image.new("RGB", (W, H), "white")
d = ImageDraw.Draw(img)

d.text((W / 2, 22), "Daughter board meter check: CD4504 rails and level shifting (cartridge removed)", font=F_T,
       fill="black", anchor="mt")
d.text((W / 2, 68), "Move the red hook only with the boost OFF. The firmware turns the boost on just for each reading.",
       font=F_B, fill=(180, 0, 0), anchor="mt")

# --- photo for orientation (coordinates in the original 3024 px wide photo; photos/ holds a smaller copy) -------
photo = Image.open(PHOTO)
k = photo.width / 3024
crop = photo.crop(tuple(round(v * k) for v in (504, 1129, 2621, 2520)))
crop.thumbnail((620, 620))
px, py = 40, 120
img.paste(crop, (px, py))
sx = crop.width / (2621 - 504)
sy = crop.height / (2520 - 1129)
for name, (x0, y0, x1, y1) in {"U1": (1190, 1350, 1572, 1996), "U2": (1774, 1361, 2177, 2016)}.items():
    box = (px + (x0 - 504) * sx, py + (y0 - 1129) * sy, px + (x1 - 504) * sx, py + (y1 - 1129) * sy)
    d.rectangle(box, outline=(255, 200, 0), width=4)
    d.text(((box[0] + box[2]) / 2, box[1] - 6), name, font=F_H, fill=(255, 200, 0), anchor="mb",
           stroke_width=3, stroke_fill="black")
d.text((px, py + crop.height + 10), "Component side, header on the left, JST bottom right.", font=F_S, fill="black")
d.text((px, py + crop.height + 34), "On both chips the dot (pin 1) is at the bottom right.", font=F_S, fill="black")

# --- pinout drawings -----------------------------------------------------------------------------------------
LEFT = [9, 10, 11, 12, 13, 14, 15, 16]   # top to bottom, as on the board
RIGHT = [8, 7, 6, 5, 4, 3, 2, 1]
NAMES = {1: "VCC 3V3", 2: "A out", 3: "A in", 4: "B out", 5: "B in", 6: "C out", 7: "C in", 8: "VSS GND",
         9: "D in", 10: "D out", 11: "E in", 12: "E out", 13: "MODE", 14: "F in", 15: "F out", 16: "VDD rail"}


def chip(cx, top, title, marks):
    """marks: {pin: (colour, label)}"""
    bw, bh, pitch = 150, 330, 40
    x0, x1 = cx - bw / 2, cx + bw / 2
    d.text((cx, top - 12), title, font=F_H, fill="black", anchor="mb")
    d.rectangle((x0, top, x1, top + bh), fill=(40, 40, 40), outline="black", width=2)
    d.ellipse((x1 - 34, top + bh - 34, x1 - 16, top + bh - 16), outline="white", width=3)
    d.text((cx, top + bh / 2), "CD4504", font=F_B, fill="white", anchor="mm")
    for side, pins in (("L", LEFT), ("R", RIGHT)):
        for k, p in enumerate(pins):
            y = top + 25 + k * pitch
            lx0, lx1 = (x0 - 34, x0) if side == "L" else (x1, x1 + 34)
            col, label = marks.get(p, ((190, 190, 190), None))
            d.rectangle((lx0, y - 9, lx1, y + 9), fill=col, outline="black")
            d.text(((lx0 + lx1) / 2, y), str(p), font=F_P, fill="black", anchor="mm")
            name = NAMES[p] + (f"  <- {label}" if label and side == "R" else "")
            if side == "L":
                name = (f"{label} ->  " if label else "") + NAMES[p]
                d.text((lx0 - 8, y), name, font=F_S if not label else F_B, fill="black" if not label else col,
                       anchor="rm")
            else:
                d.text((lx1 + 8, y), name, font=F_S if not label else F_B, fill="black" if not label else col,
                       anchor="lm")


RED, BLK, GRN, BLU = (220, 30, 30), (30, 30, 30), (0, 150, 70), (40, 90, 220)
chip(1010, 160, "U1 (left chip)", {8: (BLK, "BLACK hook (GND), stays here"), 16: (RED, "step 1")})
chip(1850, 160, "U2 (right chip)", {16: (RED, "step 2")})
d.text((1010, 520), "Then, on whichever chip read 7.6 V:", font=F_B, fill="black", anchor="mt")
d.text((1850, 520), "and on whichever chip read 12.6 V:", font=F_B, fill="black", anchor="mt")
chip(1010, 590, "7.6 V chip", {4: (GRN, "step 3: D1 out")})
chip(1850, 590, "12.6 V chip", {15: (BLU, "step 4: DCLK out")})

# --- steps table ---------------------------------------------------------------------------------------------
ty = 960
d.text((40, ty), "Steps (board on, boost off between steps; the firmware session runs the commands)", font=F_H,
       fill="black")
rows = [
    ("Setup", "Power off. Ribbon main J5 -> daughter header. ORIGINAL 3-pin cable J6 -> daughter JST. No cartridge.",
     "Black hook on U1 pin 8 (GND). Power on."),
    ("1", "Red hook on U1 pin 16.  -> boost on", "Expect 7.6 V or 12.6 V (note which). Boost off."),
    ("2", "Red hook on U2 pin 16.  -> boost on", "Expect the other rail (12.6 V or 7.6 V). Boost off."),
    ("3", "Red hook on pin 4 of the 7.6 V chip.  -> boost on, then cart level d1 high",
     "D1 LOW: about 0 V.  D1 HIGH: about 7.6 V. Then level off, boost off."),
    ("4", "Red hook on pin 15 of the 12.6 V chip.  -> boost on, then cart level dclk high",
     "DCLK LOW: about 0 V.  DCLK HIGH: about 12.6 V. Then level off, boost off."),
]
y = ty + 44
for step, action, expect in rows:
    d.rectangle((40, y - 4, W - 40, y + 72), outline=(200, 200, 200))
    d.text((60, y + 34), step, font=F_H, fill="black", anchor="lm")
    d.text((160, y + 6), action, font=F_B, fill="black")
    d.text((160, y + 38), expect, font=F_S, fill=(60, 60, 60))
    y += 80
d.text((40, y + 8), "Pins 4 and 15 are the outputs Sprite_tm's reference design predicts. If a reading is 0 V when "
                    "it should be high, stop and tell the session: the channel is elsewhere.",
       font=F_S, fill="black")
d.text((40, y + 34), "F3/F5 (the MOSFETs at the top) are never driven statically and are not part of this check.",
       font=F_S, fill="black")

img.save(OUT)
print("saved", OUT, img.size)
