# Measurements for the ToTest setup

Brett measured his printer on 2026-11-15 for the **right side, motor holes** setup and the gantry end. This page records what was measured, where, how, and the results. The build in `polydye_mount.py` uses these numbers.
- **To re-measure:** follow the same steps, then edit the constants (some need a [conversion](#if-you-edit-the-constants-yourself)) and run `python polydye_mount.py`. The build must pass.
- **Method:** the BLTouch is the reference. It sits exactly right of the nozzle (`y_offset` 0), and its body bottom is a known height. That avoids squaring points down to the bed. Heights are measured with the nozzle at Z 0 (paper-thin on the bed).

## Results

| What | Result | Used as |
|---|---|---|
| `[stepper_x]` travel | 0–250 (the physical stop; was 229 in printer.cfg) | `STEPPER_X`, `X_LIMIT` |
| `[stepper_y]` travel | −22–208 | `STEPPER_Y` |
| Slicer print area | 229 × 208 | `BED_X`, `BED_Y` |
| `[bltouch]` offsets | x 35, y 0, z 3.05 | `BLT_X`, `BLT_Y` |
| Wipe position (Brett's choice) | X 245 | `X_WIPE` |
| **B**: BLTouch body bottom above the bed | 7 (stowed pin tip at 3) | `BLT_B` |
| Screw pattern S1, S2, S5, S6 | motor's 4 tapped side holes, 20 × 25 mm (Creality's drawing); Brett: 19/18 × 25, diagonals 33 | `MOTOR_PITCH_Y/Z` |
| S6 to the BLTouch body's front edge | 12 (so S6 is 19 in front of the nozzle line) | `MOTOR_S6` |
| S6 centre above the bed | 30.41 | `MOTOR_S6` |
| S2–S3, S3–S4 | 8, 12 | `RIGHT_SCREWS` |
| Screw heads | Ø5.3; S2, S3 2 mm tall; S4, S5, S6 1 mm; S1 is an empty threaded hole, flush with F | `HEAD_D`, `RIGHT_SCREWS` |
| **C**: "Caution Hot" cover off the face F | 0.5; back edge about 1.5 behind S6 | `BLOWER_GUARD` |
| **M15**: BLTouch centre back to the X rail's front edge | 25 | `CARRIAGE_Y` |
| **G1**: BLTouch body's right side to the housing's left end, at X 245 | −5 (it overlaps by 5) | `TENS_X0` = 35 + 7 − 5 = 37 |
| **G2**: BLTouch centre back to the housing's front face | 31 | `TENS_Y0` |
| **G3**: BLTouch body bottom up to the housing's underside | 20 | `TENS_Z0` = 7 + 20 = 27 |
| **G4**: housing length, height, depth | 58, 27, 28.5 | `TENS_L`, `TENS_H`, `TENS_D` |
| **T1**: front screw from the left end, above the underside | 8, 14 | `TENS_SCREW` |
| **T2**: idler slot from the left end | 19 to 45 | `TENS_SLOT` |
| **T3**: lower wheel nut from the left end, below the underside; its bolt sticks out in front | 8, 20; 8 | `WHEEL_NUT` |
| **K**: knob diameter, past the housing's right end | 18, 10 | `KNOB_D`, `KNOB_L` |
| **P1**: Z carriage plate's right edge from the housing's left end | 21 (its top nut is 9 from the left end) | `ROLLER_X1` |
| **P2**: housing's front face back to the top wheel nut | 17 | `ROLLER_Y0` |
| Interface board | defined by upstream's holder: its slot is 1.72 wide, for a 1.6 board | `PCB_T` |
| **E1** (M24): top of the Sprite over the motor, above the bed (2026-11-16) | 64.1 (the motor drawing gives the same: 8.65 above S1/S2) | `SPRITE_TOP_Z` |
| **E3**: the filament lever, pressed | swings left and down, behind the motor top | `LEVER` |
| **E4**: the filament leaving the inlet | straight up, always | `FILAMENT` |
| **M22**: daughter board, width × height | 30 × 38 | `DB_W`, `DB_H` |
| **M23**: the kit's FFC | 60 mm, contacts on opposite sides | `FFC_KIT_L` |

**Not measured yet:**
- **Pogo-pin length:** check it with `fit_holder_ring` and the shims once a cartridge arrives.
- **Heatsink fins' front edge (H):** still a photo estimate; the pads in front of it are trimmed to stay clear.
- **F:** the face's position, taken from the Zero-Y bracket's geometry (probe axis 9 mm out).
- **The printed case:** its thickness and J5 position, and the main board's thickness.
- **Screw lengths:** S2, S5 and S6, to buy replacements 1.5 mm longer.
- **The cartridge.**
- **The filament inlet's position:** taken from the top photo (X −0.7, Y +5 from the nozzle). E2, the gear window, wasn't needed: the motor drawing puts the motor's top between 42 and 16 mm in front of the nozzle.

## 1. From printer.cfg

These were read from Brett's live Klipper config through Moonraker. Brett then raised `position_max` to 250, the physical stop he measured.

## 2. Right side of the Sprite

![Right side of the Sprite](../images/measure_right.jpg)

- **S1, S2, S5, S6** are the motor's four tapped side holes.
  - Creality's drawing of the Sprite motor (BJ42D09-20V02) gives them as 4 × M3-6H, **3 mm deep**, in a 20 × 25 mm rectangle.
  - Brett's ruler measurements agree: 19 and 18 across, 25 up, diagonals 33; the exact diagonal is 32.0.
- **Anchor:** one screw places the whole pattern.
  - **Front/back:** from S6's centre to the front edge of the BLTouch's white body, measured at S6's height (12). The body is Ø14 on the nozzle line, so S6 is 7 + 12 = 19 in front of it.
  - **Height:** S6's centre above the bed with the nozzle on the bed (30.41).
- **B:** with the nozzle at Z 0 and the pin stowed, from the bed to the bottom of the BLTouch's white body (7).
- **Heads:** diameter and height with calipers. S1 has no screw.
- **C:** the cover's face stands out from F by 0.5 (depth rod).

## 3. Behind the toolhead

![From above](../images/measure_top.jpg)

**M15:** from the hole in the middle of the Zero-Y bracket (the BLTouch's centre) straight back to the front edge of the X rail, or to the carriage plate if that's closer. The result was 25.

## 4. Right end of the X gantry

Home, then move to the wipe position: `G1 X245 F3000` (any Z). Every gantry measurement is taken there, using the BLTouch as the reference.

![Gantry end, toolhead at X 245](../images/measure_gantry_toolhead.png)
![The parts of the gantry end](../images/measure_gantry.jpg)

**G1, G2, G3:** where the housing is, relative to the BLTouch.

![G2](../images/measure_g2.png)
![G3](../images/measure_g3.png)

**G4:** the housing's size. Measure its depth from above or behind.

![G4](../images/measure_g4.jpg)

**T1, T2, T3:** the front screw, the idler slot and the lower wheel nut, all measured from the housing's left end.

![T1](../images/measure_t1.jpg)
![T2](../images/measure_t2.jpg)
![T3](../images/measure_t3.jpg)

**K and P:** the knob, and the right Z carriage plate with its top wheel nut.

![K](../images/measure_k.jpg)
![P1](../images/measure_p.jpg)
![P2](../images/measure_p2.png)

## 5. Interface board

Its size is set by upstream's Cartridge Holder, which the board was made for: the slot in its contact-end wall is 1.72 mm wide, for a 1.6 mm board. Our holder's channel matches.

The one thing still open is the pogo pins' length. Check it with the `fit_holder_ring` coupon and the preload shims, or measure it like this:

![Pogo pin](../images/measure_iface_pin.png)

These photos show the board's width and thickness, and the pin heights, if you ever need to check them:

![Interface board](../images/measure_interface.jpg)

![Width and thickness](../images/measure_iface_tw.jpg)
![Pin heights](../images/measure_iface_h.jpg)

## 6. Daughter board, FFC and the Sprite's top

<a id="daughter-board-and-ffc"></a>
The daughter board lies flat over the Sprite's motor, turned 45°, in the `daughter_bracket` tray (see [the README](README.md#where-the-daughter-board-goes)). Brett measured these on 2026-11-16.

**E1:** with the nozzle touching the bed, from the bed up to the flat top of the Sprite over the motor. The result was 64.1 mm.

![E1](../images/measure_e1.jpg)

**E3 and E4:** the lever and the filament, seen from above. The lever swings left and down when pressed, so it stays behind the motor top. The filament goes straight up from the inlet. E2, the gear window, wasn't needed: the motor drawing gives the motor top's front and back.

![E3 and E4](../images/measure_e2_e4.jpg)

**M22:** the board across its wide part, edge to edge without the white JST (W), and from the top of the narrow tab to the J1 edge (H). The result was 30 × 38 mm. The connector positions are scaled from the photo at that size.

![Daughter board: W and H](../images/measure_daughter.jpg)

**M23:** the kit's flat cable. It is 60 mm long, with its contacts on opposite sides at the two ends.
- **Fit:** the route to J1 over the motor needs 36 mm (41 mm with the holder at the bottom of its slots). The rest arches over the deck.
- **Replacement:** if one is ever needed, it must be the same kind: 16-way, 0.5 mm pitch, contacts on opposite sides.

![FFC: length and contact sides](../images/measure_ffc.png)

## If you edit the constants yourself

Most results go straight into their constant. These need converting:

| Result | Constant | Conversion | Brett's values |
|---|---|---|---|
| S6 to the BLTouch body's front edge (a), S6 height (h) | `MOTOR_S6` | (`BLT_Y` − 7 − a, h) | (−19, 30.41) |
| G1 | `TENS_X0` | `BLT_X` + 7 + G1 | 35 + 7 − 5 = 37 |
| G2 | `TENS_Y0` | `BLT_Y` + G2 | 31 |
| G3 | `TENS_Z0` | `BLT_B` + G3 | 7 + 20 = 27 |
| M15 | `CARRIAGE_Y` | `BLT_Y` + M15 | 25 |
| T1 thread | 3rd value in `TENS_SCREW` (hole size) | thread + 0.6 | 4.6 (fits M3 or M4) |
| Pin height above the board, free (P) | `POGO_GAP` | P − about 1 (the preload) | not measured; 2.5 assumed |
| Pin centres above the board's bottom edge (h1, h2) | `POGO_Z` (the holder's frame: board bottom at `BOARD_Z0` = 14.2) | h + 14.2 | not measured; 18.0 and 31.5 assumed |
| J5 from the case's left edge and up from its bottom edge, case standing as in the cradle | `CASE_J5` (upstream's STL frame: left edge at `CASE_X[0]` = −24.24, bottom edge at `CASE_Y[0]` = −32.06) | (from left − 24.24, up − 32.06) | not measured; (−12.2, 22.4) assumed |
| Main board's thickness | `MB_PCB_T` | as measured; the case screws must still use each insert's whole thread (the build checks it) | not measured; 1.6 assumed |