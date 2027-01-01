# PolyDye cartridge mount for the Sprite Pro (Ender 3 V2)

These are printable parts that hold the PolyDye HP 63/302/123/803 cartridge beside a Creality **Sprite Pro** extruder on an Ender 3 V2.
- **Layout:** the cartridge goes on the Sprite's **right side, on the motor's four side holes, with the BLTouch left where it is** (ink passes along **Y**). The daughter board lies on a tray over the Sprite's motor, and the main board and a cartridge wiper sit on the [right end of the gantry](#right-gantry-end-main-board-and-wiper). Other layouts were designed and [rejected](#rejected-layouts).
- **Script:** everything comes from one parametric Python script, [`polydye_mount.py`](polydye_mount.py). It builds every part, checks them for collisions, and exports print-ready STLs and the preview images below.
- **Status: in use on Brett's Ender 3 V2 since November 2026, with upstream's first-version `Cartridge Holder.stl`, which this mount needs** (see [what to print](#totest-what-to-print)). The November ink tests used upstream's holder.
  - Brett measured his printer on 2026-11-15 ([results and method](ToTest/MEASURE.md)). The carrier and the gantry end use those numbers; values still marked `MEASURE` in the script are estimates.
  - A cartridge holder of our own was also designed and tried, then dropped: the cartridge snagged on the interface board's pogo pins as it slid down. Upstream's holder loads properly: the cartridge goes in at about 45° against the top pins, then rotates down onto the rest. Our holder, its fit coupon, the pogo shims and its height gauge were removed.
  - The carrier's screws didn't sit flush on the Sprite's face (Brett used washers). That isn't fixed in the model yet.
  - The cartridge's pogo contact is intermittent in use, with upstream's first-version holder (see the top-level README, "Known issues"): the interface board needs holding in line.
  - Upstream has since published `STL/Hotend/Cartridge Holder V2.stl` (2025-07-24: "Improved cartridge holder, better pogo contact. Tight tolerance."). It hasn't been tried here or checked against our carrier; it may help the contact problem.
  - Both wiper arms are kept, because which one is on Brett's printer isn't confirmed; see [which wiper arm](#which-wiper-arm).
  - Print the [fit coupons](#fit-test-coupons) first.

## ToTest: what to print

[`ToTest/`](ToTest/) holds our parts to print. Its [README](ToTest/README.md) records what we found and why we chose this configuration. [`stl/`](stl/) keeps the wiper arm designed for upstream's holder. Print in this order:

| # | STL | What for |
|---|---|---|
| 1 | `ToTest/fit_motor_side` | Coupon: the carrier's plate on the motor's four side holes. Screw it on to check the hole pattern and that it sits flat |
| 2 | `ToTest/fit_gantry_clamp` | Coupon: the clamp's right-hand 12 mm, on the end of the tensioner housing |
| 3 | `ToTest/fit_holder_interface` | Coupon: the holder's bolt slots and nut tunnels, cut from the carrier's holder plate. Bolt upstream's holder to it |
| 4 | `ToTest/side_carrier_motor_ypass` | The carrier: on the motor's side holes, over the Zero-Y bracket, holds upstream's cartridge holder |
| 5 | `ToTest/height_gauges` | The 0.90 mm gauge: sets the holder's height |
| 6 | `ToTest/gantry_clamp`, `ToTest/mb_cradle`, [`stl/wiper_arm_upstream_holder`](stl/wiper_arm_upstream_holder.stl) | Gantry end: main board and wiper. `ToTest/wiper_arm` was laid out for the dropped holder of ours (see [which wiper arm](#which-wiper-arm)) |
| 7 | `ToTest/daughter_bracket` | Tray that holds the daughter board flat over the Sprite's motor, turned 45°, screwed to the carrier's deck |

From upstream, the original PolyDye by cooljjj33 ([cooljjj33/PolyDye](https://github.com/cooljjj33/PolyDye)). Both are in the PolyDye fork that publishes this project, [Brett-D/PolyDye](https://github.com/Brett-D/PolyDye), as upstream published them:
- [`STL/Hotend/Cartridge Holder.stl`](https://github.com/Brett-D/PolyDye/blob/main/STL/Hotend/Cartridge%20Holder.stl): **required**, the cartridge holder (the first version, not V2). It bolts to the carrier's holder plate.
- [`STL/MB_Case/MB_Base.stl` and `MB_Lid.stl`](https://github.com/Brett-D/PolyDye/tree/main/STL/MB_Case): required, the main-board case. The cradle bolts to the three nut pockets in the base's back.

## Layout: right side, on the motor's side holes

The cartridge's nozzle columns run along its long side, and ink is laid down by moving across them. So the cartridge's orientation sets the **ink pass axis** the firmware has to use.

| Carrier | Ink pass | Cartridge from hotend nozzle (nominal) | Inkable (of the 229 × 208 print area) | BLTouch (probe reaches Y) |
|---|---|---|---|---|
| [`side_carrier_motor_ypass.stl`](ToTest/side_carrier_motor_ypass.stl) | **Y** (bed moves) | X +61.1, Y −8.7 | X 61–229, Y 0–199 (70 %) | **unchanged**, on the Zero-Y bracket (0–208) |

The offsets and the area are for upstream's holder. The area uses the stepper travel from `printer.cfg` (X 0–250, Y −22–208) and the slicer's 229 × 208 print area.

Brett's idea: use only the motor's four side holes and leave the BLTouch alone.
- **Mounting:**
  - A plate screws to S1, S2, S5 and S6. These are the Sprite motor's four tapped side holes, in an exact 20 × 25 mm rectangle (Creality's motor drawing). S1 is empty today; S5 and S6 go through the "Caution Hot" cover.
  - The plate rises to a deck over the Zero-Y bracket. The deck carries the plate the holder bolts to, behind the BLTouch.
  - The deck ends at the holder's outer end, so the holder can use its full height slots with the interface board and its FPC cable.
  - Beside the Sprite, the back web stays out of the space the X carriage plate may take (X ≤ +32, Y ≥ 15 from the nozzle). That space isn't measured: M15 was taken at X 35.
  - The holder sits just right of the BLTouch, as far back as the wiper arm allows. That is why its Y offset is only −8.7.
- **BLTouch:** stays on its Zero-Y bracket. `[bltouch]` offsets, Z offset and bed mesh don't change. The deck over it is solid: it is the only link from the motor plate to the holder plate, and a 14 mm hole there left a neck of 18 mm². The probe's cable leaves sideways (forward) in the 14 mm gap between the bracket's arm and the deck.
- **Daughter board:** upstream clips it to the holder's contact end, but here that end is 2 mm from the BLTouch. As in Brett's photo, it lies flat over the Sprite's motor instead, turned 45° so J1 faces the holder. [`daughter_bracket`](ToTest/daughter_bracket.stl) is a tray that holds it there, screwed to the carrier's deck.
  - **Tray:**
    - It lies on the deck and reaches over the motor, 7 mm above the motor top.
    - The board slides in from its J1 end along two rails (a wall with a lip over each long edge, 0.3 mm round the board and 0.45 mm above it) to a stop at its tab end. It rests on a pad clear of its solder tails. The back rail stops short of the JST, which overhangs that edge.
    - Two M3×6 screws go into heat-set inserts in the deck: one through an ear on a tongue at the deck's front, one through a tab just past the board's J1 end, beside J1 and clear of the JST. That second screw's head keeps the board from sliding back out, and it goes in and out with the board in place.
  - **Clearances:**
    - The board's parts face up, about 78 mm above the nozzle tip; the ribbon socket's top is about 89 mm.
    - The board, its JST plug and the tray stay 15 mm from the filament, which goes straight up from the inlet. The filament lever swings left, behind the board.
  - **FFC:** the kit's 60 mm cable. It leaves the interface board straight up, arches over the deck and runs straight into J1, twisting 45° on the way (no folds).
    - **Length:** the route needs 37 mm at the nominal holder height (42 mm with the holder at the bottom of its slots). The rest goes into the arch, whose top is about 93 mm above the nozzle tip (90–98 mm over the slot travel).
    - **Cartridge:** keep the arch over the deck, left of the cartridge. The cartridge then lifts straight out past it, 0.55 mm away at the connector.
    - **Same pins as upstream:** upstream's cable bends 180° over the holder's end. This one bends 90° and twists 45°, matching the turned board, so the contact side and pin order are unchanged. Don't fold it or add a half twist.
  - **Ribbon:** the board's ribbon socket is further from the gantry end. Brett's 300 mm ribbon is too tight; use a 400 mm one.
  - **Rejected placements:**
    - **Upright on the deck:** too tall, and in the filament's way.
    - **Tilted 40° over the motor:** Brett preferred it flat; the FFC also needed a Z-fold.
    - **Flat over the Sprite's top, square to it:** covers the filament inlet.
    - **On the holder's front face:** no room for the 30 × 38 mm board without covering what the holder needs there, and the FFC would need folds too.
    - **Upstream's spot:** needs the holder 9 mm further right, costing 4 % of the inkable area.
  ![Daughter board over the motor](images/daughter_board_mount.png)
- **Heatsink:** the plate stays in front of the fins (its pads are trimmed flat there). The space beside the fins is as open as it is today.
- **Holes:** the motor's side holes have only 3 mm of thread. Each screw must be exactly 1.5 mm longer than the one it replaces (the carrier's lug is 1.5 mm), never more.
- **Result:** more inkable area (70 %) than any of the rejected layouts, and the probe still reaches the whole print area.

![Right side, motor holes](images/assembly_right_y_motor.png)

### Rejected layouts

These were designed, checked and compared, then dropped. Their STLs, renders and generator code were removed; they are in the git history up to commit `c760f3f`. Their figures are from that comparison, made with the holder of ours that was later dropped; it put the cartridge 2.5 mm further left than upstream's does, which gave the chosen layout 71 %.

| Layout | Inkable | Why it was dropped |
|---|---|---|
| Front of the Sprite (also with a built-in BLTouch arm) | 63 % | The cartridge sat 78 mm in front of the nozzle, so it couldn't ink the back 78 mm of the bed. It also relied on unmeasured photo estimates of the motor face |
| Right side on the Zero-Y screws, ink passes along X | 60 % | The least inkable area, a pass axis different from stock PolyDye, and the BLTouch had to move to the stock front-left bracket, where it can't probe the back 40 mm of the bed |
| Right side on the Zero-Y screws, ink passes along Y | 68 % | The BLTouch also had to move to the stock bracket, losing the back 40 mm |
| Right side on six screws, BLTouch in the middle (Brett's first pick) | 66 % | It moved the BLTouch: new offsets, spacers and recalibration, and no probing of the back 30 mm. Its six screw positions came from a photo |

### Other parts

| Part | STL | Notes |
|---|---|---|
| **Cartridge holder** (upstream's, required) | [`STL/Hotend/Cartridge Holder.stl`](https://github.com/Brett-D/PolyDye/blob/main/STL/Hotend/Cartridge%20Holder.stl) in Brett-D/PolyDye | The first version, not V2. It bolts to the carrier's holder plate with two M3 screws and nuts. See [the cartridge holder](#the-cartridge-holder). |
| Height gauge | [`ToTest/height_gauges.stl`](ToTest/height_gauges.stl) | 0.90 mm, notched. Sets the holder's height without touching the nozzles. |

## Right gantry end: main board and wiper

It follows upstream's CR-6SE setup, mirrored to the right. Three parts sit on the X belt-tensioner housing (the one with the blue knob) and ride up and down with the gantry, so the cartridge can wipe at any print height. The housing's position and size were measured with the toolhead at the wipe position, X 245.

| Part | STL | What it does |
|---|---|---|
| Gantry clamp | [`gantry_clamp.stl`](ToTest/gantry_clamp.stl) | Saddle over the housing with a cheek down its front and back. The housing's own front screw locates it, slotted ±1 mm in X. Two M3 screws under the housing, right of the wiper arm, clamp the cheeks. It stays clear of the idler slot, the knob, the lower Z-wheel nut and its bolt, and the right Z carriage plate. |
| Main-board cradle | [`mb_cradle.stl`](ToTest/mb_cradle.stl) | Two posts behind upstream's printed case (`STL/MB_Case/MB_Base.stl` + `MB_Lid.stl`), which stands on its bottom edge, lid facing the front. The case bolts to them through the three M3 nut pockets in the base's back: hex pegs fill the pockets, and the main board's own screws, as M3×12, run through the pegs into M3×4 brass heat-set inserts pressed into the posts from the back. The top, sides and front stay open, so the USB-C ports and SD slot are free. Tie points: a lug on the left post for the ribbon, one on the right for the side USB-C lead. Four M3 screws hold it to the saddle. About 9 cm³, a third of the earlier walled cradle. |
| Wiper arm | [`stl/wiper_arm_upstream_holder.stl`](stl/wiper_arm_upstream_holder.stl) | A post on the clamp's front cheek, with slots for ±4 mm of height, and a foot running under the cartridge's path to a cup. The cup holds a damp sponge under the cartridge snout when the nozzle is at X 245. This is the arm designed for upstream's holder. [`ToTest/wiper_arm.stl`](ToTest/wiper_arm.stl) is the same arm laid out for the dropped holder of ours, with the cup 2.5 mm further left: with upstream's holder, the nozzles reach its sponge from nozzle X 228.8, just inside the 229 print area. See [which wiper arm](#which-wiper-arm). |

**X limits:** `[stepper_x] position_max` must be **250** (the toolhead's physical stop; already set on Brett's printer). The wipe goes to X 245. The slicer's print area stays 229 × 208.

**Wipe:**
- Move to X 245, then stroke along X to about 225 and back, a few times. This sweeps along the nozzle columns, like upstream. Never go past 250.
- The sponge sits 0.75 mm above the nozzle plate, so it presses into it.
- On the way in, the holder's walls pass above the sponge. Only the cartridge touches it.
- **Print-area edge** (with the arm for upstream's holder): the nozzles only reach the sponge past nozzle X 231, beyond the 229 print area.
  - The far end of the snout (not the nozzles) starts to brush it at about X 226.
  - Prints in the last 3 mm of the print area's right edge will drag the snout's tip over the damp sponge.
- **Parking:** upstream's holder sits 0.35 mm below the cartridge's nozzle plate. Between X 245 and 250 its underside drags on the sponge, so don't park the toolhead there.

Example: `G1 X245 F6000`, then `G1 X225`, `G1 X245`, repeated 3 times.

<a id="which-wiper-arm"></a>**Which wiper arm:** both arms are kept for now, because which one is on Brett's printer isn't confirmed. They look alike (24.5 and 24.2 mm wide, same height and depth); the cup sits 2.5 mm further along on one. To tell a printed arm apart, stand it on its foot and find the side where the cup overhangs the post the most (toward the toolhead when mounted). Measure from the cup's outer end face on that side to the post's side face on the same side:
- **10.5 mm:** `wiper_arm`, laid out for the dropped holder of ours. On the other side, the cup ends 0.3 mm short of the post's face.
- **8.0 mm:** `wiper_arm_upstream_holder`, designed for upstream's holder. On the other side, the cup sticks out 2.2 mm past the post's face.

**Clearance:** the script sweeps the whole toolhead (Sprite, carrier, holder and cartridge) from X 95 to the 250 stop and checks it never touches these parts.
- The case's top is about 150 mm above the nozzle tip. It sits right of the Z upright, outside the top frame bar.
- At full Z height, check that nothing else on your printer (spool holder, cables) is above it.

**Ribbon:** these lengths assume J5 sits under the lid's 9 × 24 mm slot.
- J5 to the daughter board's ribbon socket is about 281 mm in a straight line at X min, and 77 mm at the wipe position.
- Brett's 300 mm ribbon leaves almost nothing for the bends at X min. Use a 400 mm ribbon (2×7, 1.27 mm pitch, straight-through IDC); it leaves about 119 mm for the bends.
- At the wipe position the spare length has to fold up. Run the ribbon on edge (its width vertical) so it bends sideways in a loop, like the flat cable in a desktop inkjet. Keep the loop above the holder.
- If the loop sags toward the print, tie it to a support (a PTFE tube or a strip of spring steel) or use a small drag chain.
- The JST power lead (J6) to the daughter board has to make the same run.

![Gantry end](images/assembly_gantry_end.png)

## 1. Measure

All numbers are in the printer frame: origin at the hotend nozzle tip, X to the right, Y toward the back of the printer, Z up. Edit the matching constant at the top of `polydye_mount.py`, then rebuild. [`ToTest/MEASURE.md`](ToTest/MEASURE.md) shows where each measurement is on photos of the printer, how to take it, and Brett's results from 2026-11-15. **Bold** rows were measured; the others are still estimates.

| # | Measure | Constant | Now |
|---|---|---|---|
| M1 | Distance from the nozzle to the front face of the motor (the "Ender" label), front to back. Keep-out model only | `MOTOR_FACE_Y` | −35 (the measured side holes put it near −41) |
| M2 | Centre of the 4 motor screws: left/right of the nozzle, and height above the nozzle tip. Also how far left of the nozzle the blower's outside face is. Keep-out model only | `MOTOR_CX`, `MOTOR_CZ`, `SPRITE_LEFT_X` | 3.5, 40 (the side holes put the axis near 42.9), −28 |
| M3 | Lowest point of the duct/heater block (apart from the nozzle), above the nozzle tip | `SPRITE_BOTTOM_Z` | 4 |
| M4 | How far the black part under the motor (the one with two metal pins) sticks out in front of the motor face. Keep-out model only | `LOWER_PROTRUSION` | 12 |
| M6 | Stock probe bracket on the front-left: its extent. Keep-out model only | `STOCK_TAB` | |
| **M7** | **BLTouch `x_offset`/`y_offset` (printer.cfg) and the bottom of its body above the nozzle tip (B)** | `BLT_X`, `BLT_Y`, `BLT_B` | **35, 0; B = 7** |
| **M9/M10** | **Klipper `[stepper_x]`/`[stepper_y]` limits (printer.cfg) and the slicer's print area** | `STEPPER_X`, `STEPPER_Y`, `BED_X`, `BED_Y` | **X 0–250, Y −22–208; 229 × 208** |
| M11 | Interface board: PCB thickness, how far the pogo pins stick out, board width at the pins | `PCB_T`, `POGO_GAP`, `BOARD_W` | 1.6 (upstream's slot is 1.72), 2.5, 24. Only the FFC route uses them |
| M12 | Heatsink fins on the right side, below the Zero-Y screws: front/back and top/bottom | `HEATSINK` | Y −16…9, Z 25…39.5 |
| **M13** | **"Caution Hot" blower-duct cover: how far it sticks out from the right side, and its back edge** | `BLOWER_GUARD` | **0.5 proud of F; back edge about 1.5 behind S6** |
| **M14** | **The screws on the right side.** S1, S2, S5 and S6 are the motor's side holes: an exact 20 × 25 mm pattern from Creality's motor drawing, placed by S6 (12 mm in front of the BLTouch body, 30.41 above the nozzle tip). S2–S3 8 and S3–S4 12 (ruler). Heads Ø5.3; S2 and S3 are 2 mm tall, S4–S6 1 mm; S1 is an empty hole | `MOTOR_S6`, `MOTOR_PITCH_Y/Z`, `RIGHT_SCREWS`, `HEAD_D` | **S1, S5 Y −39; S2, S6 Y −19; S3 −11; S4 +1. Z 55.41 (top row) and 30.41 (cover)** |
| **M15** | **To the right of the Sprite, the X rail's front edge behind the nozzle** | `CARRIAGE_Y` | **25** |
| **M17** | **With the nozzle at the wipe position X 245: the X tensioner housing's left end, right of the nozzle** (G1 = −5: the BLTouch body overlaps it by 5) | `TENS_X0` | **+37** |
| **M18** | **Tensioner housing: length, depth, height; front screw (T1); idler slot (T2); lower wheel nut (T3); knob (K)** | `TENS_L/D/H`, `TENS_SCREW`, `TENS_SLOT`, `WHEEL_NUT`, `KNOB_D/L` | **58 × 28.5 × 27; T1 8, 14; slot 19–45; nut 8 from the left end, 20 below, its bolt 8 out in front; knob Ø18, 10 out** |
| **M19** | **Housing front face behind the nozzle (G2), and its underside above the nozzle tip (G3)** | `TENS_Y0`, `TENS_Z0` | **31; 27** |
| **M20** | **Right Z carriage plate: its right edge from the housing's left end (P1), and its top wheel nut behind the housing's front face (P2).** The X carriage's right end is assumed to reach the housing at the 250 stop | `ROLLER_X1`, `ROLLER_Y0`, `CARRIAGE` | **21; 17**; carriage to +32 |
| M21 | Upstream's case, printed and assembled: thickness, and where the ribbon header J5 is on the lid; the main board's thickness | `CASE_T`, `CASE_J5`, `MB_PCB_T` | 15.96; under the 9 × 24 mm slot; 1.6 |
| **M22** | **Daughter board: width and height** (connector positions scaled from the photo at that size; see [MEASURE](ToTest/MEASURE.md#daughter-board-and-ffc)) | `DB_W`, `DB_H`, `DB_J1`, `DB_HEADER`, `DB_JST` | **30 × 38** |
| **M23** | **The kit's FFC between the daughter board and the interface board: length, and which side its contacts are on** | `FFC_KIT_L` | **60 mm, contacts on opposite sides** |
| **M24** | **The Sprite's top over the motor, above the bed with the nozzle touching it (E1)**. The motor drawing gives the same | `SPRITE_TOP_Z`, `MOTOR_TOP` | **64.1** |
| **M25** | **The filament lever and the filament (E3, E4):** the lever swings left and down; the filament goes straight up. The inlet's position is from the top photo | `LEVER`, `FILAMENT` | **left/down; straight up**; inlet X −0.7, Y +5 |
| Cartridge | Once you have one: length, rim width, rim underside to nozzle plate, length of the nozzle columns | `CART_LEN`, `RIM_W`, `RIM_DROP`, `NOZZLE_ARRAY_L` | 46.3, 32.1, 35.95, 13 |

`POGO_GAP` is the distance from the board's pin face to the cartridge contacts. The model uses it to place the interface board in upstream's holder, where the FFC starts.

The holder's height slots tolerate an error of −5 to +6 mm in the carrier's anchor height (`MOTOR_S6` and `RIGHT_SCREWS`). Everything else in the table must be right for the carrier to fit.

**Keep-out model only:** M1, M2, M4 and M6 shape the model of the Sprite's front and left side. The carrier and the tray stay clear of it, so these are still photo estimates. M5 and M16 were for the [rejected layouts](#rejected-layouts).

## 2. Build

```
python -m venv .venv
.venv\Scripts\pip install -r hardware/mount/requirements.txt
.venv\Scripts\python hardware/mount/polydye_mount.py                    # parts + checks + images
```

- **Checks:** the script prints each one and exits with status 1 if any fails. They cover:
  - each part and each fit coupon is a single solid;
  - no collisions with the toolhead keep-out model, the BLTouch, the X rail or the X carriage plate;
  - upstream's holder slides its full −6/+9 mm height slots, and the interface board with its FPC connector and cable room, without hitting the carrier;
  - the cartridge lifts straight out of the holder without hitting the carrier;
  - the heatsink air gap stays clear;
  - if Brett's Zero-Y bracket STL is in `.cache/zero_y_bracket.stl` (not committed), the carrier clears it by at least 0.5 mm;
  - the deck over the BLTouch keeps at least 100 mm² of section; the daughter board slides into its tray with clearance, past the holder and cartridge, and the gate screw keeps it in; the board, tray and plugs clear the Sprite's top (motor, filament inlet, lever), the filament by 4 mm, the toolhead, the holder over its slot travel and the cartridge's lift; the kit's 60 mm FFC reaches J1 over the whole slot travel and its arch clears everything, including the cartridge lifting out;
  - bolt-hole positions and the cartridge's seat against upstream's holder STL;
  - gantry end:
    - the clamp, cradle, case and wiper arms against the housing, knob, Z carriage plate, wheel bolt and upright, including at both ends of their adjustment slots;
    - the case on the cradle's pegs and going onto them from the front; the pegs in the real nut pockets of upstream's `MB_Base.stl` (at least 0.1 mm clearance); the M3×12 case screws using each insert's whole thread; at least 1.5 mm of plastic round each insert; the cable-tie tunnels open beside the case, not behind it;
    - the whole toolhead with upstream's holder swept from X 95 to the 250 stop, also with the gantry ±4 mm off its modelled height;
    - the sponge under the nozzles at X 245, but only beyond the print area, with the arm designed for upstream's holder (the other arm's results print as notes);
    - the ribbon's reach (fails if it can't reach at X min).
- **Report:** it prints the pass axis, the cartridge offsets, the inkable area and the BLTouch's reach.
- **Upstream files:** the first run downloads upstream's holder and `MB_Base.stl` at a pinned commit into `hardware/mount/.cache/`. That folder is gitignored.

## 3. Print

**Material:** PETG at minimum. ASA or ABS is better for the carrier, which sits on the warm motor next to the heatsink. Don't use PLA.

**Settings:** 0.2 mm layers, 4 walls, 5 top/bottom layers, 30 % gyroid infill.

The STLs are already in print orientation:

| STL | Orientation | Supports |
|---|---|---|
| `side_carrier_motor_ypass` | upside down, deck on the bed | none |
| `daughter_bracket` | flat, tray down | none (the rails' lips are 0.9 mm overhangs) |
| `gantry_clamp` | standing on its right end | none |
| `mb_cradle` | lying on its back | none |
| `wiper_arm_upstream_holder`, `wiper_arm` | upright, on its foot | none |
| fit coupons, gauge | flat | none |

## 4. Hardware

| Qty | Part | For |
|---|---|---|
| 2 | M3×10 socket-head screws + 2 M3 hex nuts | Upstream's holder on the carrier |
| 1 + 3 | **Carrier:** one new M3×4 for the empty hole S1, and for S2, S5 and S6 screws **exactly 1.5 mm longer** than the ones there now | The motor's side holes have only 3 mm of thread: a longer screw bottoms out before it clamps |
| 2 + 2 | **Daughter-board tray:** M3×4 heat-set inserts (Ø4 hole) in the carrier's deck, and **M3×6** socket-head screws (an M3×8 would bottom out) | `daughter_bracket` on the carrier |
| 1 | 2×7 IDC ribbon, 1.27 mm pitch, straight through, **400 mm** | Main board J5 to the daughter board; Brett's 300 mm one is too tight with the board over the motor |
| 2–4 | Cable ties, 2.5 mm | Ribbon and JST lead to the carrier |

The kit's 60 mm FFC reaches the daughter board at any holder height (the route needs 37–42 mm; the rest arches over the deck). A 40–45 mm FFC of the same kind (16-way, 0.5 mm pitch, contacts on opposite sides) would sit flatter, but isn't needed.

**Gantry end:**

| Qty | Part | For |
|---|---|---|
| 1 | A screw like the tensioner housing's front screw, **5 mm longer** (M18) | Locates the clamp |
| 2 | M3×35 socket-head screws + 2 M3 nuts | Clamp screws under the housing |
| 9 | M3×4 heat-set inserts (Ø4 hole) | 4 in the saddle top (cradle), 2 in the front cheek (wiper arm), 3 in the cradle's back (case screws) |
| 4 | M3×6 button-head or countersunk screws | Cradle to saddle; the heads sit flush under the case |
| 3 | M3×12 screws | Case to cradle. They replace the main board's own screws: through the board, its standoffs and the cradle's pegs into the inserts in the cradle's back. Leave the nuts out of the base's pockets (the pegs go there) |
| 2 | M3×8 screws + washers | Wiper arm to the front cheek. Longer screws would touch the housing |
| 1 | Sponge, cut to about 20 × 26 × 7 mm (cellulose kitchen sponge) | Wiper cup; keep it damp with distilled water |
| 3–4 | Cable ties, 2.5 mm | USB-C leads, ribbon and JST lead |

## 5. Assemble

1. **Fit the carrier.**
   - Leave the BLTouch and its Zero-Y bracket where they are.
   - Take out S2, S5 and S6 one at a time and note each length; their replacements are 1.5 mm longer. S5 and S6 also hold the "Caution Hot" cover, so put it back if it moves.
   - Hold the carrier against the Sprite, its deck over the Zero-Y bracket, and screw it on through the four Ø6.5 bores: the new M3×4 in S1, the longer screws in S2, S5 and S6. Snug, not tight: there are only 3 mm of thread.
   - Lead the BLTouch's cable out forward under the deck (there is 14 mm above the bracket's arm).
   - Press one M3×4 insert into the tongue at the front of the deck and one into the deck's top where `daughter_bracket`'s back tab lands (the deck has the holes). Screw the tray on through its front ear with an M3×6; the back screw goes in after the board (step 7). The tray reaches over the motor.
2. **Fit the nuts:** drop one M3 nut into each of the two tunnels in the top edge of the plate the holder bolts to.
3. **Fit the interface board** into upstream's holder: it goes in the slot inside the holder's contact-end wall, pogo pins facing the cartridge pocket, as in upstream's [How-To](https://www.level9000.co.za/How-To.html).
4. **Bolt on the holder:** two M3×10 screws through the holder's two holes into the nuts in the plate's tunnels, finger tight.
   - The holder sits in line with S6's bore, 15 mm out from it. To reach S6 later, take the holder off.
5. **Set the height:**
   - Home the printer and bring the hotend nozzle down to touch the bed.
   - Slide the 0.90 mm height gauge under the holder. Keep it away from the cartridge snout.
   - Lower the holder onto the gauge and tighten both screws.
   - This puts the cartridge nozzle plate 1.25 mm above the bed (target 1.0–1.5).
6. **Insert the cartridge**, upstream's way: contacts toward the interface board, tilted about 45° so its contacts meet the top pogo pins first, then rotate it down into the holder onto the rest. The spring tabs hold its rim.
7. **Daughter board and wiring:**
   - Slide the daughter board into the tray from its J1 end, parts up, tab end first, until it stops. Its edges go under the two rails.
   - Put the M3×6 screw through the tray's back tab, just past J1 and beside it. Its head keeps the board in; take it out to remove the board.
   - The ribbon's IDC socket pushes straight down onto the 2×7 header (its pins stand straight up).
   - **FFC:**
     - Plug it into the interface board's connector, exactly as the kit cable came.
     - Lead it up and over the deck in an arch, turning it 45° as it goes so it meets J1 square, and plug it straight into J1. Don't fold it or flip it.
     - Keep the arch over the deck, left of the cartridge, so the cartridge lifts out past it.
   - Plug the ribbon onto the 2×7 header and the JST lead into the JST, and tie both to the carrier.
   - Route them along the X gantry to the main board.
8. **Configure:**
   - **`[bltouch]` offsets:** unchanged.
   - Set the firmware's `[polydye]` cartridge offset and pass axis (Y).

**Gantry end:**
1. **Inserts:** press four M3×4 inserts into the saddle top and two into the front cheek.
2. **Clamp:**
   - Remove the tensioner housing's front screw.
   - Set the clamp over the housing and refit the screw, 5 mm longer, loosely through the slot in the front cheek.
   - Fit the two M3×35 screws under the housing, with nuts in the back cheek. Tighten them until the cheeks grip.
3. **Cradle and case:**
   - Press an M3×4 insert into each of the three holes in the cradle's back, flush with the face. Do it first: once the cradle is on, its back is 1 mm from the Z carriage plate.
   - Screw the cradle to the saddle with four M3×6 screws.
   - Take the lid off the case and leave the nuts out of the base's three pockets. Press the case onto the cradle's pegs, lid side to the front.
   - Screw the main board down with three M3×12 screws, through the board and the pegs into the inserts. Refit the lid.
4. **Wiper:**
   - Screw the arm to the front cheek with two M3×8 screws and washers, mid-slot.
   - Cut the sponge, wet it and press it into the cup.
5. **Set the wipe:**
   - Move to X 245 with the cartridge fitted and the hotend nozzle touching the bed.
   - Raise or lower the arm on its slots until the sponge presses about 0.5–1 mm into the cartridge's nozzle plate. Don't go higher: 2.75 mm past that, the cup's rim reaches the snout.
   - To centre the sponge under the nozzles, loosen the two clamp screws and the housing screw, slide the clamp (±1 mm), then retighten.
   - If it needs more than that, correct `TENS_X0` (M17) and reprint the wiper arm. Do the same if you change the wipe position (`X_WIPE`).
6. **Cables:**
   - Tie the USB-C leads (J7 to the Pi, J4 power) to the top tab or the right lug. Leave a short loop so the plugs aren't strained.
   - Tie the ribbon (J5) and the JST lead (J6) to the left lug, then route them to the toolhead as described under [ribbon](#right-gantry-end-main-board-and-wiper).

## 6. Offsets, bed area and clearance

- **Offsets:**
  - The cartridge offsets in the [layout table](#layout-right-side-on-the-motors-side-holes) (X +61.1, Y −8.7, for upstream's holder) are nominal. Calibrate them before printing ink.
  - On Brett's printer the offset print gave `offset_x` 65.497 and `offset_y` −9.4197. They aren't confirmed: the last check print wasn't readable.
  - Upstream's method measures from the hotend nozzle to the centre of the cartridge nozzles. X is positive with the cartridge to the right, and Y is negative with it in front.
  - The firmware's `[polydye]` parameters take the calibrated values and the pass axis.
- **Inkable bed area:**
  - The cartridge sits 61 mm right of the nozzle, so it can't reach the left 61 mm of the bed. Place colour prints on the rest.
  - Plain plastic printing still uses the whole print area, because the nozzle's travel doesn't change.
  - The steppers travel X 0–250 and Y −22–208 around a 229 × 208 print area. The extra X travel only helps a cartridge on the left, and the extra Y travel at the front only helps one mounted in front.
- **Bed clips and clearance:**
  - Upstream's holder is the lowest part: its underside is about 0.9 mm above the hotend nozzle tip (0.35 mm below the cartridge's nozzle plate, from our cartridge model), and it travels everywhere the toolhead does.
  - Any clip or object under its path taller than about 0.9 mm will be hit, including during normal printing.
  - Use the magnetic sheet, or keep clips on the left edge, beyond the holder's reach. Check this against your travel limits.
- **Print surface:** the holder and cartridge pass about 1 mm above each new layer, so warped or curled prints will hit them.

## The cartridge holder

Upstream's `STL/Hotend/Cartridge Holder.stl`, the first version, is required. Its bolt holes, back face and cartridge height were measured from the STL, and the carrier's holder plate takes it with two M3 screws and nuts in height slots.

| | Upstream `Cartridge Holder.stl` |
|---|---|
| Size, material | 55.0 × 40.6 × 43.9 mm, 16.5 cm³ |
| Bolts to the carrier | 2 × M3, 37.11 mm apart, 6.09 mm height step |
| Cartridge | rim rests on the wall tops; spring tabs squeeze the sides of the rim; lips on the contact-end wall |
| Loading | at about 45° with the cartridge's contacts against the top pogo pins, then rotated down onto the rest |
| Interface board | tapered slot inside the contact-end wall, 1.72 mm wide for the 1.6 mm board |
| Underside relative to the nozzle plate | about 0.35 mm **below** it (from our cartridge model) |
| Daughter board | upstream clips it to the contact end; here it sits on `daughter_bracket` over the Sprite's motor |
| On Brett's printer | used for all the ink tests since November 2026. Its pogo contact is intermittent (see the top-level README, "Known issues") |

A holder of our own was also designed: snap tongues over the rim, a straight board channel, and an underside above the nozzle plate. It was printed in November 2026 and dropped, because the cartridge snagged on the pogo pins as it slid down; it wasn't used for the ink tests. Upstream's `Cartridge Holder V2.stl` ("better pogo contact") hasn't been tried.

## Fit-test coupons

Print these first. They are small and quick, with no supports.

| STL | Tests |
|---|---|
| `fit_motor_side` | The carrier's plate on S1, S2, S5 and S6, cut below the deck. Screw it on to check the 20 × 25 pattern, the S6 anchor and that the pads sit flat (M14) |
| `fit_holder_interface` | The carrier's holder plate: slots, nut tunnels and bolt spacing, against upstream's holder |
| `fit_gantry_clamp` | Gantry end: the clamp's right-hand 12 mm, with one clamp screw. Slide it onto the end of the tensioner housing to check its depth and height (M18, M19) |

## Sources and licences

**Licence:** the files in this folder are original work, under the Noncommercial Copyleft License 1.0 like the rest of the repository's hardware (see the repository's [NOTICE.md](../../NOTICE.md)).

**Upstream PolyDye holder** ([cooljjj33/PolyDye](https://github.com/cooljjj33/PolyDye) @ `d1d5670`):
- Its bolt pattern, back-face position and cartridge height were measured from the STL so the carrier takes it.
- No upstream geometry is copied into our parts. The STL is in [Brett-D/PolyDye](https://github.com/Brett-D/PolyDye/blob/main/STL/Hotend/Cartridge%20Holder.stl) as upstream published it; the script downloads it into the gitignored `.cache/` for its checks and renders.
- Mounting procedure: [level9000.co.za How-To](https://www.level9000.co.za/How-To.html).

**Upstream main-board case** (`STL/MB_Case/`, same commit):
- The cradle bolts through the base's three nut pockets; their positions and size, and the case's outline, were measured from `MB_Base.stl` and `MB_Lid.stl`. Print the case from [Brett-D/PolyDye's `STL/MB_Case/`](https://github.com/Brett-D/PolyDye/tree/main/STL/MB_Case), as upstream published it.
- The idea of mounting the case and a sponge wiper on the gantry end comes from upstream's CR-6SE mounts. None of their geometry is used.

**Cartridge dimensions:**
- Measured from Pavel Semenov's 3D scan and contact-pad drawing, [hackaday.io/project/176931](https://hackaday.io/project/176931) (3D models CC BY-SA 4.0).
- Only dimensions were taken; the scan is not included.

**Zero-Y bracket:** the keep-out around it matches the stiffened remix of Goofball222's *Creality Sprite Extruder Zero Y Offset BLTouch/CRTouch Mount v2*. Brett's own copy of that bracket is only read from the gitignored `.cache/` for a clearance check; it isn't redistributed.

**Sprite:** the toolhead keep-out model uses Creality's published envelope plus photos and measurements of this printer. The motor's side-hole pattern (4 × M3, 3 mm deep, 20 × 25 mm) comes from Creality's published drawing of the Sprite motor BJ42D09-20V02 (dimensions only). No Creality CAD was used.
