#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-NCL-1.0 (see NOTICE.md)
"""Parametric PolyDye cartridge mount for a Creality Sprite Pro extruder (Ender 3 V2).

Builds the printable parts for the cartridge on the Sprite's right side, on the motor's four side holes with the
BLTouch left on its Zero-Y bracket and ink passes along Y, with the daughter board's tray over the motor, and for
the right end of the X gantry (a cradle for upstream's main-board case and a cartridge wiper). It checks everything
for collisions and fit, then writes print-oriented STLs and preview renders to images/. The STLs to print (TO_TEST)
go to ToTest/; stl/ keeps the wiper arm for upstream's holder, the fallback. The exit code is 1 if any check fails.

    python polydye_mount.py                    # build and check
    python polydye_mount.py --fetch-upstream   # also download upstream's Cartridge Holder and MB_Base (gitignored)
                                               # and check against them

Frames
    P  printer frame: origin at the hotend nozzle tip, X right, Y toward the back of the printer, Z up.
    U  the frame of upstream cooljjj33/PolyDye `STL/Hotend/Cartridge Holder.stl`; the cartridge's long side (its
       nozzle columns) runs along U's X. Our holder is modelled in the same frame, with the same bolt holes and the
       same cartridge height, so either holder bolts to the carrier. The layout places frame U into frame P with a
       rotation about Z and a translation (build_layout).

Values marked MEASURE are estimates from photos and published data. Measure them, edit, and rebuild.
"""
from __future__ import annotations

import argparse
import os
import sys
import urllib.request
from math import comb

import manifold3d as mf
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
SEG = 48

# ==============================================================================================================
# Sprite Pro toolhead, frame P. MEASURE: these are estimates (see README, "Measurements").
# ==============================================================================================================
MOTOR_FACE_Y = -35.0         # M1  front face of the pancake stepper (the face with the "Ender" label)
MOTOR_CX = 3.5               # M2  centre of the motor's screw square, X
MOTOR_CZ = 40.0              # M2  centre of the motor's screw square, height above the nozzle tip
MOTOR_SIZE = 42.3            # NEMA 17
MOTOR_BUMP_D, MOTOR_BUMP_H = 22.0, 2.0   # boss in the middle of the motor face
LOWER_PROTRUSION = 12.0      # M4  how far the black part under the motor sticks out in front of the motor face
LOWER_TOP_Z = MOTOR_CZ - MOTOR_SIZE / 2  # top of that part = bottom of the motor
SPRITE_BOTTOM_Z = 4.0        # M3  lowest point of the duct / heater block, apart from the nozzle
SPRITE_LEFT_X = -28.0        # M2  outside of the part-cooling blower
SPRITE_BACK_Y = 15.0
SPRITE_TOP_Z = 64.1             # E1 (measured): top of the motor, from the motor drawing and Brett's ruler
# Keep-out zones on the Sprite's front-left: the stock probe bracket (M6) and the cable bundle.
STOCK_TAB = ((-31.0, -17.6), (-47.0, -20.0), (25.0, 45.0))
LEFT_CABLES = ((-30.0, -17.6), (MOTOR_FACE_Y - 6.0, MOTOR_FACE_Y), (15.0, 40.0))

# BLTouch on Brett's Zero-Y bracket. Klipper [bltouch] x_offset 35, y_offset 0, z_offset 3.05 (printer.cfg).
BLT_X, BLT_Y = 35.0, 0.0
BLT_B = 7.0                  # measured: bottom of the BLTouch body above the nozzle tip (nozzle at Z 0)
BLT_BODY_D, BLT_BODY_L = 14.0, 36.3
BLT_EAR_Z = BLT_B + BLT_BODY_L   # top of the BLTouch ears = underside of the bracket arm
# Zero-Y bracket geometry relative to the probe, read from BLTouch_ZeroY_mount_v2 (Goofball222, remixed by Brett).
ZY_FACE_X = BLT_X - 9.0      # Sprite right side the bracket screws to (the probe axis is 9 mm out from it)
ZY_SCREW_Y = BLT_Y - 11.0
ZY_SCREW_Z = (BLT_EAR_Z - 4.0, BLT_EAR_Z + 14.0)   # two M3 screws into the Sprite, one above the other
ZY_ARM_Y = (BLT_Y - 14.0, BLT_Y + 13.0)
ZY_ARM_W = 13.0
INSERT_D, INSERT_L = 4.0, 4.0  # M3 x 4 heat-set inserts, as in Brett's remix

# ==============================================================================================================
# Upstream holder interface and the HP 63/302/123/803 cartridge, frame U.
# ==============================================================================================================
UP_COMMIT = "d1d567096dd691033934fe9a795974622803e8a5"
UP_PATH = "STL/Hotend/Cartridge Holder.stl"
UP_SIZE = 185784
UP_H1 = (-7.34, 15.13)       # (X, Z) of the left M3 hole in the holder's back plate
UP_H2 = (29.77, 21.22)       # right hole: 37.11 mm across, 6.09 mm higher
BACK_Y = -2.32               # holder back face (bolts against the carrier)
CAV_Y = (-38.58, -10.51)     # cartridge pocket between the front and back walls (28.07 mm)
RIM_REST_Z = 36.3            # wall tops; the cartridge rim sits on them
UP_X_C = -8.0                # where upstream's holder puts the cartridge contact face (model fit, +/- 1 mm)
CY = (CAV_Y[0] + CAV_Y[1]) / 2

# Cartridge dimensions, measured from Pavel Semenov's CC BY-SA 4.0 scan (hackaday.io/project/176931).
# Long axis along X, contact face at the low-X end, a 20 mm printhead snout under that end, 32 mm rim along the top.
CART_LEN, CART_W, CART_H = 46.3, 27.9, 45.5
SNOUT_LEN, SNOUT_W, SNOUT_H = 20.0, 26.7, 13.75
RIM_W, RIM_DROP = 32.1, 35.95          # rim underside to nozzle plate
RIM_OVER = (0.3, 1.5)                  # rim overhang past the contact end / the far end
NOZZLE_FROM_END = 8.0                  # nozzle-array centre from the contact face (estimate; calibration finds it)
N_Z = RIM_REST_Z - RIM_DROP            # nozzle plate height in frame U (0.35)
POGO_Z = (18.0, 31.5)                  # pogo pins on the interface board, frame U (board bottom at 14.2)

# ==============================================================================================================
# Our parts
# ==============================================================================================================
M3 = 3.4
NOZZLE_PLATE_Z = 1.25        # target: cartridge nozzle plate 1.0-1.5 mm above the hotend nozzle tip
SLOT_TRAVEL = (-6.0, 9.0)    # holder height adjustment around nominal
# The carrier's plate the holder bolts to
INT_WEB, NUT_W, NUT_T, INT_SKIN = 2.4, 5.8, 2.7, 0.9   # plate layers, front to back (M3 nut tunnel)
T_INT = INT_WEB + NUT_T + INT_SKIN
INT_Z = (5.5, 48.0)          # its lowest point above the nozzle tip; the fit coupon's top
# Holder (frame U)
WALL_T = 3.2
Z_BOT = N_Z + 1.0            # flat bottom, 1 mm above the cartridge nozzle plate
PCB_T = 1.6                  # MEASURE (M11) interface board thickness
POGO_GAP = 2.5               # board pogo face to cartridge contact face; set to pin length minus ~1 mm preload
SHIM_ROOM = 1.2              # room behind the board for a printed preload shim
X_C = -10.5                  # cartridge contact face; keeps the contact wall clear of the left bolt's head and driver
STOP_X = X_C + CART_LEN
X_BB = X_C - POGO_GAP - PCB_T  # board back face
END_OUT_X = X_BB - 3.0
LEDGE_X0 = X_BB + PCB_T + SHIM_ROOM
BOARD_W, BOARD_Z0, BOARD_H = 24.0, 14.2, 47.0
FPC_CONN_T = 3.0             # FPC connector at the top of the board, on the pin face (photos/interface_front.jpg)
FPC_ROOM = 6.0               # room above the board's top edge for the FPC to leave the connector
POGO_WIN_W = 20.0
END_TOP_Z = 47.3
STOP_TOP_Z = 35.0
TONGUE_X, TONGUE_T, TONGUE_ROOT_Z, TONGUE_FREE_Z, LIP = (7.0, 19.0), 2.0, 18.0, 20.0, 1.6
FRONT_OUT_Y = CAV_Y[0] - WALL_T

# Daughter board (M22: 30 x 38 measured; connector positions from photos/daughter_front.jpg at that scale). Board
# frame: u from the tab end toward J1, v from the header edge, n out of the component face (PCB at n -DB_T..0).
DB_W, DB_H, DB_T = 30.0, 38.0, 1.6
DB_TAB = (6.3, 29.5, 8.0)          # narrower part at the tab end: v range and its length in u
DB_J1 = (5.4, 19.4, 29.7, 38.0)    # FPC connector J1: v and u ranges; it sits on the edge, the FFC enters along -u
DB_HEADER = (0.8, 8.1, 9.0, 29.5)  # 2x7 header with the ribbon's IDC socket on it: v and u ranges
DB_JST = (23.8, 32.2, 27.5, 42.0)  # 3-pin JST: overhangs the far edge and the J1 end; its plug goes in along +v
DB_PARTS_H, DB_TAILS = 2.0, 1.5    # SMD parts on the component side, through-hole tails on the back
IDC_H, JST_H = 11.5, 7.0           # IDC socket height (from the board) and JST housing height
FFC_W, FFC_PLUG, FFC_KIT_L = 9.0, 3.0, 60.0   # 16-way 0.5 mm FFC; length inside each connector; the kit's (M23:
                                              # 60 mm, contacts on opposite sides)
# The board lies flat over the Sprite's motor and the deck's front, turned about Z so J1
# faces back and right, straight at the interface board's FPC connector (Brett's photo). A tray screwed to the deck
# holds it; the FFC runs straight from J1 to above the connector and turns down into it.
DB_ROT = 45.0                      # degrees: the board's J1 end turned from +X toward +Y
FFC_RUN = 19.0                     # J1 to the point above the interface board's connector, along the board
FFC_LEAD = 3.0                     # the FFC runs straight out of J1 for this long
FFC_ARCH = (4.0, 6.0, (-6.0, 8.0))   # its shape: straight up out of the interface board's connector, straight
                                     # into J1, and the arch's top pulled left and back (X, Y) off the midpoint
FILAMENT = (-0.7, 5.0)             # filament axis (X, Y), from the top photo; it goes straight up (E4)
FIL_GAP = 4.0                      # nothing on the toolhead comes closer to the filament's axis than this
MOTOR_TOP = ((ZY_FACE_X - 42.3, ZY_FACE_X), (-42.0, -16.0))   # Sprite motor's top face (drawing), at SPRITE_TOP_Z
LEVER = ((-28.0, -4.0), (-2.0, 16.0), (60.0, 76.0))            # filament lever on the Sprite's top (swings left/down)
BRK_T, BRK_LIP, BRK_CLEAR = 3.0, 2.0, 0.3   # tray under the board; walls round its edges; their clearance
BRK_RAIL = (0.45, 1.6, 0.6)        # the rails' lips over the board's edges: underside and top above the board, and how
                                   # far they reach over it (0.9 mm overhangs when printed tray down)
DECK_TONGUE = ((33.0, 43.5), (-54.0, -44.5))   # the carrier's deck runs on forward here, under the tray's ear
BRK_EAR_SCREW = (38.5, -50.0)      # the tray's front M3 x 6 screw, through its ear into an insert in the tongue
DB_GATE = (DB_H + BRK_CLEAR + 2.8, DB_JST[0] - 2.8 - 0.3)   # its back M3 x 6 screw (board u, v): just past the
                                   # board's J1 end, beside J1 and clear of the JST's overhang, so it goes in and out
                                   # straight down; its head stops the board sliding out
SCREW_HEAD = (5.6, 3.0)            # M3 socket head: diameter, height

# Printer, from printer.cfg (via Moonraker): stepper travel, and the slicer's print area (229 x 208)
STEPPER_X, STEPPER_Y = (0.0, 250.0), (-22.0, 208.0)
BED_X, BED_Y = 229.0, 208.0
PETG = 1.27  # g/cm3

# ==============================================================================================================
# The Sprite's right side. The carrier bolts to the motor's four side holes (S1, S2, S5, S6; Brett's idea) and
# leaves the BLTouch and its Zero-Y bracket alone. A plate on the four holes rises to a deck over the bracket, which
# carries the holder's back plate.
# ==============================================================================================================
RIGHT_FACE_X = ZY_FACE_X
HEATSINK = ((20.0, RIGHT_FACE_X), (-16.0, 9.0), (25.0, 39.5))           # M12 exposed fins, under the Zero-Y screws
BLOWER_GUARD = ((20.0, RIGHT_FACE_X + 0.5), (-48.0, -17.5), (10.0, 37.0))  # "Caution Hot" cover: 0.5 proud of F
                                                                           # (measured), back edge ~1.5 behind S6
# Motor side holes (Sprite motor BJ42D09-20V02 drawing: 4 x M3-6H, only 3 mm deep, in a 20 x 25 mm rectangle): S6
# measured at 19 in front of the BLTouch axis (12 from S6 to the BLTouch body) and 30.41 above the nozzle tip.
MOTOR_S6 = (BLT_Y - BLT_BODY_D / 2 - 12.0, 30.41)
MOTOR_PITCH_Y, MOTOR_PITCH_Z = 20.0, 25.0
# Screws on the Sprite's right side: (Y, Z, X of the surface under the head, head height). Brett's labels in
# brackets. S1 is an empty threaded hole; S2-S3 = 8 and S3-S4 = 12 (ruler).
RIGHT_SCREWS = {
    "zero_y_upper": (ZY_SCREW_Y, ZY_SCREW_Z[1], RIGHT_FACE_X, 2.0),                                       # S3
    "zero_y_lower": (ZY_SCREW_Y, ZY_SCREW_Z[0], RIGHT_FACE_X, 2.0),
    "row_back": (ZY_SCREW_Y + 12.0, MOTOR_S6[1] + MOTOR_PITCH_Z, RIGHT_FACE_X, 1.0),                      # S4
    "row_front": (MOTOR_S6[0], MOTOR_S6[1] + MOTOR_PITCH_Z, RIGHT_FACE_X, 2.0),                           # S2
    "motor_top": (MOTOR_S6[0] - MOTOR_PITCH_Y, MOTOR_S6[1] + MOTOR_PITCH_Z, RIGHT_FACE_X, 0.0),           # S1
    "guard_back": (MOTOR_S6[0], MOTOR_S6[1], RIGHT_FACE_X + 0.5, 1.0),                                    # S6
    "guard_front": (MOTOR_S6[0] - MOTOR_PITCH_Y, MOTOR_S6[1], RIGHT_FACE_X + 0.5, 1.0),                   # S5
}
HEAD_D = 5.3
CARRIAGE_Y = 25.0            # measured: right of the Sprite, the X rail's front edge is 25 behind the nozzle
HOTEND_CABLES = ((RIGHT_FACE_X, RIGHT_FACE_X + 10.0), (8.5, 23.0), (15.0, 50.0))   # red loop behind the BLTouch
                                                                                    # (photos, MEASURE)
MOTOR_SCREWS = ("motor_top", "row_front", "guard_front", "guard_back")
LUG_T = 1.5                  # plastic under each screw head (each screw is 1.5 mm longer than the one it replaces)
RELIEF = 1.5                 # the carrier's back face stands this far off the Sprite, apart from the screw pads
MOTOR_PAD_D = 8.5            # lug under each head (head 5.3, bore 6.5); trimmed flat in front of the heatsink fins
MOTOR_PLATE_T = 5.0
ZY_BRACKET = ((ZY_FACE_X, ZY_FACE_X + ZY_ARM_W), (ZY_SCREW_Y - 4.5, ZY_ARM_Y[1]),
              (ZY_SCREW_Z[0] - 4.0, ZY_SCREW_Z[1] + 4.5))   # keep-out around Brett's bracket (its STL fits inside)
BLT_EARS = ((BLT_X - 5.75, BLT_X + 5.75), (BLT_Y - 13.0, BLT_Y + 13.0), (BLT_EAR_Z - 2.5, BLT_EAR_Z))
MOTOR_DECK_Z = (ZY_BRACKET[2][1] + 0.7, ZY_BRACKET[2][1] + 9.7)   # deck over the bracket
X_HOLD_M = BLT_X + BLT_BODY_D / 2 + 1.5   # holder's contact end, just past the BLTouch
MOTOR_REAR_Y = 19.5          # rear of the holder plate: 1.5 mm in front of the wiper arm's post, 5.5 in front of the
                             # X rail; its front face 13.5 clears the bracket arm and the BLTouch ears (Y 13)

# ==============================================================================================================
# Right end of the X gantry: main-board cradle and cartridge wiper (they move up and down with the gantry, so the
# cartridge wipes at any print height). Frame P with the toolhead at the wipe position X_WIPE: X is measured from
# the nozzle there. Measured by Brett with the BLTouch as the reference (MEASURE.md, G1-G4, T1-T3, K, P).
# ==============================================================================================================
X_WIPE = 245.0                  # Brett's choice: nozzles only reach the sponge beyond the 229 print area
X_LIMIT = STEPPER_X[1]          # 250, the physical stop; parts must clear the toolhead up to here
TENS_X0 = BLT_X + BLT_BODY_D / 2 - 5.0   # G1: at X 245 the BLTouch body's right side is 5 past the housing's left end
TENS_L, TENS_D, TENS_H = 58.0, 28.5, 27.0   # G4 housing length (X), depth (Y), height (Z)
TENS_Y0 = BLT_Y + 31.0          # G2 housing front face: 31 behind the BLTouch axis
TENS_Z0 = BLT_B + 20.0          # G3 housing underside: 20 above the BLTouch body's bottom
TENS_SCREW = (8.0, 14.0, 4.6)   # T1 screw in the housing's front face: from its left end, above its underside, hole
TENS_SLOT = (19.0, 45.0)        # T2 idler slot in the housing's top, from its left end
KNOB_D, KNOB_L = 18.0, 10.0     # K blue tensioner knob on the housing's right end
WHEEL_NUT = (8.0, 20.0, 11.0, 8.0)  # T3 lower Z-wheel nut: from the housing's left end, below its underside,
                                    # diameter, and how far its bolt sticks out in front of the housing
ROLLER_X1, ROLLER_Y0 = 21.0, 17.0   # P the right Z carriage plate and its top wheel nut: they end this far right of
                                    # the housing's left end, start this far behind its front face, and rise above it
CARRIAGE = ((-35.0, TENS_X0 - (X_LIMIT - X_WIPE)), (15.0, 34.0), (35.0, 75.0))   # X-rail carriage + Sprite plate,
                                    # moves with the nozzle; it reaches the housing at the 250 stop (assumed). Not
                                    # measured beside the Sprite (M15 was taken at X 35), so the carriers keep out
CLAMP_T, SADDLE_T = 5.0, 5.0
CLAMP_DROP = 9.0                # the cheeks reach this far below the housing, for the two clamp screws
CLAMP_SCREW_X = (42.0, 53.0)    # from the housing's left end (right of the wiper arm, so they stay reachable)
SCREW_SLIDE = 1.0               # +/- slot on the housing's own screw (more would hit the Z carriage plate)
WIPER_X = 30.0                  # wiper arm centre, from the housing's left end
WIPER_INSERT_Z = (TENS_Z0 + 6.0, TENS_Z0 + TENS_H - 8.0)   # heat-set inserts in the front cheek for the wiper arm
CRADLE_INSERTS = ((10.0, 2.5), (50.0, 2.5), (12.0, 10.0), (50.0, 10.0))  # saddle inserts: from the housing's left
                                                                         # end, behind the clamp's front face
# Upstream's main-board case (MB_Base + MB_Lid, coordinates of their STLs) stands on its bottom edge, lid to the front.
CASE_X, CASE_Y = (-24.24, 35.99), (-32.06, 57.09)
CASE_OUTLINE = ((-24.24, -28.6), (-20.8, -32.06), (32.5, -32.06), (35.99, -28.6), (35.99, 4.0), (25.0, 12.6),
                (25.0, 53.6), (21.4, 57.09), (-20.5, 57.09), (-24.24, 53.6))   # narrower above case Y 12.6
CASE_T = 10.43 + 5.53           # base walls + lid (the base's alignment tabs go 3 mm into the lid). MEASURE (M21)
CASE_J5 = (-12.0, 22.4)         # ribbon header J5: assumed under the 9 x 24 mm slot in the lid. MEASURE (M21)
# Openings: USB-C in the +X wall (case Y -15.4..-3.5) and in the +Y wall (case X -15.3..-3.4), SD slot in the +Y wall
# (X 3.4..19.5). The cradle stays behind the case, clear of all of them.
CASE_LEFT = 5.4                 # the case's left edge, from the housing's left end
# The base's floor (the case's back, as it stands) has three M3 nut pockets under the main board's standoffs. The
# cradle bolts to them: hex pegs fill the pockets, and the board's own screws, made longer, run on into brass heat-set
# inserts pressed into the cradle's back. Measured from upstream's MB_Base.stl (case frame).
CASE_NUTS = ((-14.49, -21.60), (27.44, -21.36), (-16.26, 41.12))   # pocket centres; each has a corner along case X
CASE_NUT_AF, CASE_NUT_D = 5.93, 2.9   # pockets: smallest width across flats (they taper from 6.0-6.16) and depth
CASE_STANDOFF_Z = 5.3           # top of the standoffs (where the board sits) above the case's back face
MB_PCB_T = 1.6                  # main-board thickness. MEASURE (M21)
FLANGE_T, CRADLE_T = 4.0, 5.0   # case bottom edge above the saddle (pads under it); posts behind the case (post A is
                                # 1 mm in front of the Z carriage plate, so they can't be thicker)
PEG_AF, PEG_H = 5.6, 2.4        # hex pegs into the case's nut pockets
POST_R, BAND_H = 6.0, 8.0       # posts round each case screw; band joining their feet
MB_SCREW_L = 12.0               # M3 x 12: board, standoff, peg and the whole insert, ending flush with the cradle's back
# Wiper: a damp sponge in a cup under the cartridge snout at X max; the arm adjusts +/- ARM_SLOT on its slots.
WIPE_TOP_Z = 2.0                # sponge top above the nozzle tip (0.75 mm into the cartridge nozzle plate)
SPONGE_T = 7.0
NOZZLE_ARRAY_L = 13.0           # length of the nozzle columns along the cartridge (MEASURE with a cartridge)
SPONGE_MARGIN = 1.0             # sponge reaches this far past the left end of the nozzle columns at X max
CUP_RIM_Z = -1.5                # low, so raising the arm a little too far squeezes the sponge before the rim hits
FOOT_Z0, FOOT_T = -7.0, 4.0
ARM_W, ARM_T, ARM_SLOT = 14.0, 5.0, 4.0
RIBBON_L = 400.0                # ribbon to use (main board J5 to the daughter board): Brett's 300 mm one is too short
RIBBON_HAVE = 300.0             # once the daughter board sits over the motor


# ------------------------------------------------------------------------------------------------------------
# Geometry helpers
# ------------------------------------------------------------------------------------------------------------
def box(x0, x1, y0, y1, z0, z1):
    return mf.Manifold.cube([x1 - x0, y1 - y0, z1 - z0]).translate([x0, y0, z0])


def union(parts):
    return mf.Manifold.batch_boolean(list(parts), mf.OpType.Add)


def cs(pts):
    pts = [list(map(float, p)) for p in pts]
    a = sum(x0 * y1 - x1 * y0 for (x0, y0), (x1, y1) in zip(pts, pts[1:] + pts[:1]))
    return mf.CrossSection([pts if a > 0 else pts[::-1]])


def prism_x(section, x0, x1):
    """Extrude a CrossSection drawn in (y, z) along X."""
    return section.extrude(x1 - x0).transform([[0, 0, 1, x0], [1, 0, 0, 0], [0, 1, 0, 0]])


def prism_y(section, y0, y1):
    """Extrude a CrossSection drawn in (x, z) along Y."""
    return section.extrude(y1 - y0).transform([[1, 0, 0, 0], [0, 0, -1, y1], [0, 1, 0, 0]])


def cyl_x(d, x0, x1, y, z):
    return mf.Manifold.cylinder(x1 - x0, d / 2, d / 2, SEG).rotate([0, 90, 0]).translate([x0, y, z])


def cyl_y(d, y0, y1, x, z):
    return mf.Manifold.cylinder(y1 - y0, d / 2, d / 2, SEG).rotate([-90, 0, 0]).translate([x, y0, z])


def cyl_z(d, z0, z1, x, y, d1=None):
    return mf.Manifold.cylinder(z1 - z0, d / 2, (d1 or d) / 2, SEG).translate([x, y, z0])


def obround_y(d, y0, y1, x, z0, z1):
    """Hole through Y, stretched into a slot from z0 to z1 (centres)."""
    c = mf.CrossSection.circle(d / 2, SEG)
    return prism_y(mf.CrossSection.batch_hull([c.translate([x, z0]), c.translate([x, z1])]), y0, y1)


def bounds(m):
    b = m.bounding_box()
    return np.array(b[:3]), np.array(b[3:])


def rot(m, rx=0.0, ry=0.0, rz=0.0):
    return m.rotate([rx, ry, rz])


def to_bed(m):
    lo, hi = bounds(m)
    c = (lo + hi) / 2
    return m.translate([-c[0], -c[1], -lo[2]])


# ------------------------------------------------------------------------------------------------------------
# Cartridge holder (our design, frame U)
# ------------------------------------------------------------------------------------------------------------
def tongue(front):
    """Snap tongue: a free beam from Z 20 up, with a lip that hooks over the cartridge rim."""
    s = -1 if front else 1
    y_in = CY + s * (RIM_W / 2 + 0.3)
    y_out = y_in + s * TONGUE_T
    top = N_Z + CART_H + 0.15
    beam = box(*TONGUE_X, min(y_in, y_out), max(y_in, y_out), TONGUE_ROOT_Z, top + 2.0)
    y_root = y_in + s * 0.5   # overlap into the beam so the lip fuses with it
    lip = prism_x(cs([(y_root, top), (y_in - s * LIP, top), (y_in - s * LIP, top + 0.4), (y_root, top + 2.0)]),
                  *TONGUE_X)
    return beam + lip


def holder_body(with_tongues=True):
    x1 = STOP_X + 3.0
    parts = [
        box(END_OUT_X, x1, FRONT_OUT_Y, CAV_Y[0], Z_BOT, RIM_REST_Z),        # front wall
        box(END_OUT_X, x1, CAV_Y[1], BACK_Y, Z_BOT, RIM_REST_Z),             # back wall, bolts to the carrier
        box(END_OUT_X, X_C - 0.3, FRONT_OUT_Y, BACK_Y, Z_BOT, END_TOP_Z),    # contact end, carries the board
        box(STOP_X, x1, FRONT_OUT_Y, BACK_Y, Z_BOT, STOP_TOP_Z),             # datum stop at the far end
    ]
    body = union(parts)

    cuts = []
    for x, z in (UP_H1, UP_H2):
        cuts.append(cyl_y(M3, CAV_Y[1] - 1, BACK_Y + 1, x, z))
        cuts.append(cyl_y(6.0, CAV_Y[1] - 1, CAV_Y[1] + 3.2, x, z))            # socket head sinks into the back wall
        cuts.append(cyl_y(7.0, FRONT_OUT_Y - 1, CAV_Y[0] + 1, x, z))          # driver access through the front wall
    for y0, y1 in ((FRONT_OUT_Y - 1, CAV_Y[0] + 0.01), (CAV_Y[1] - 0.01, BACK_Y + 1)):
        cuts.append(box(TONGUE_X[0] - 0.8, TONGUE_X[1] + 0.8, y0, y1, TONGUE_FREE_Z, RIM_REST_Z + 1))
    # Interface board: slides down a channel at the contact end with its pogo pins facing the cartridge.
    cuts.append(box(X_BB, LEDGE_X0, CY - BOARD_W / 2 - 0.25, CY + BOARD_W / 2 + 0.25, BOARD_Z0, END_TOP_Z + 1))
    cuts.append(box(LEDGE_X0 - 0.01, X_C, CY - POGO_WIN_W / 2, CY + POGO_WIN_W / 2, BOARD_Z0 + 1.0, END_TOP_Z + 1))
    cuts.append(box(LEDGE_X0, X_C, CY - RIM_W / 2 - 0.5, CY + RIM_W / 2 + 0.5, RIM_REST_Z - 0.5, END_TOP_Z + 1))
    body = body - union(cuts)
    if with_tongues:
        body = body + tongue(True) + tongue(False)
    return body


def cartridge_u(x_c=X_C):
    """Simplified HP 63-family cartridge seated in the holder (frame U), contact face at x_c."""
    return union([
        box(x_c, x_c + CART_LEN, CY - CART_W / 2, CY + CART_W / 2, N_Z + SNOUT_H, N_Z + RIM_DROP),
        box(x_c, x_c + SNOUT_LEN, CY - SNOUT_W / 2, CY + SNOUT_W / 2, N_Z, N_Z + SNOUT_H),
        box(x_c - RIM_OVER[0], x_c + CART_LEN + RIM_OVER[1], CY - RIM_W / 2, CY + RIM_W / 2, N_Z + RIM_DROP,
            N_Z + CART_H),
    ])


def nozzle_u(x_c=X_C):
    return np.array([x_c + NOZZLE_FROM_END, CY, N_Z])


def board_u():
    return box(X_BB, X_BB + PCB_T, CY - BOARD_W / 2, CY + BOARD_W / 2, BOARD_Z0, BOARD_Z0 + BOARD_H)


def board_travel_u():
    """Room the interface board needs as the holder slides its slot travel: board, FPC connector and cable room."""
    return box(X_BB, X_BB + PCB_T + FPC_CONN_T, CY - BOARD_W / 2, CY + BOARD_W / 2, BOARD_Z0 + SLOT_TRAVEL[0],
               BOARD_Z0 + BOARD_H + SLOT_TRAVEL[1] + FPC_ROOM)


# ------------------------------------------------------------------------------------------------------------
# Fit-test coupons and small parts
# ------------------------------------------------------------------------------------------------------------
def pogo_shims():
    return union([box(0, BOARD_W - 0.6, 0, 19.0, 0, 0.5), box(BOARD_W + 4, 2 * BOARD_W + 3.4, 0, 19.0, 0, 1.0)])


def height_gauges():
    """Slip under the holder (not the cartridge) with the hotend nozzle touching the bed: thick = our holder,
    thin (with a notch) = upstream's. Each puts the cartridge nozzle plate at NOZZLE_PLATE_Z."""
    ours = NOZZLE_PLATE_Z - N_Z + Z_BOT
    upstream = NOZZLE_PLATE_Z - N_Z
    thin = box(0, 40, 26, 46, 0, upstream) - box(-1, 6, 42, 47, -1, 2)
    return union([box(0, 40, 0, 20, 0, ours), thin])


def coupon_interface():
    """The carrier's plate the holder bolts to (frame U), up to INT_Z's top: a strip round each slot and its nut
    tunnel, joined along the top. Checks that the holder's bolts line up and slide the whole slot travel."""
    dz = NOZZLE_PLATE_Z - N_Z
    x0, x1 = END_OUT_X - 1.0, STOP_X + 4.0
    plate, cuts = holder_mount_u(x0, x1, INT_Z[0], INT_Z[1])
    keep = [box(x - 7.0, x + 7.0, BACK_Y - 1, BACK_Y + T_INT, INT_Z[0] - dz, INT_Z[1] - dz) for x, _ in (UP_H1, UP_H2)]
    keep.append(box(x0, x1, BACK_Y - 1, BACK_Y + T_INT, INT_Z[1] - 6.0 - dz, INT_Z[1] - dz))
    return (plate - union(cuts)) ^ union(keep)


def coupon_holder_ring():
    """Top 8 mm of our holder. Bars outside the side walls bridge the snap-tongue windows, so it prints as one piece."""
    z0 = RIM_REST_Z - 8.0
    ring = holder_body(with_tongues=False) ^ box(-100, 100, -100, 100, z0, RIM_REST_Z)
    lo, hi = bounds(ring ^ box(TONGUE_X[0] - 3.0, TONGUE_X[0] - 1.0, -100, 100, z0, RIM_REST_Z))   # walls by the window
    bars = [box(TONGUE_X[0] - 3.0, TONGUE_X[1] + 3.0, y0, y1, z0, z0 + 2.0)
            for y0, y1 in ((lo[1] - 1.5, lo[1] + 0.5), (hi[1] - 0.5, hi[1] + 1.5))]
    return union([ring] + bars)


# ------------------------------------------------------------------------------------------------------------
# Keep-out model of the toolhead (frame P)
# ------------------------------------------------------------------------------------------------------------
def toolhead_env():
    """The Sprite, today's BLTouch on Brett's Zero-Y bracket, the screw heads the carrier doesn't use, the cables and
    the X carriage, as named keep-outs."""
    yf = MOTOR_FACE_Y
    env = {
        "Sprite body": box(SPRITE_LEFT_X, ZY_FACE_X, yf, SPRITE_BACK_Y, LOWER_TOP_Z, SPRITE_TOP_Z),
        "duct / hotend": box(SPRITE_LEFT_X, ZY_FACE_X, yf, SPRITE_BACK_Y, SPRITE_BOTTOM_Z, LOWER_TOP_Z),
        "part under the motor": box(SPRITE_LEFT_X + 1, ZY_FACE_X + 1, yf - LOWER_PROTRUSION, yf, SPRITE_BOTTOM_Z,
                                    LOWER_TOP_Z),
        "motor boss": cyl_y(MOTOR_BUMP_D, yf - MOTOR_BUMP_H, yf, MOTOR_CX, MOTOR_CZ),
        "stock probe bracket": box(*STOCK_TAB[0], *STOCK_TAB[1], *STOCK_TAB[2]),
        "cables front-left": box(*LEFT_CABLES[0], *LEFT_CABLES[1], *LEFT_CABLES[2]),
        "hotend nozzle": cyl_z(6.0, 0.0, SPRITE_BOTTOM_Z, 0, 0, 1.0),
        "heatsink fins": box(*HEATSINK[0], *HEATSINK[1], *HEATSINK[2]),
        "blower duct cover": box(*BLOWER_GUARD[0], *BLOWER_GUARD[1], *BLOWER_GUARD[2]),
    }
    for name, (y, z, x, h) in RIGHT_SCREWS.items():
        if name not in MOTOR_SCREWS and h > 0:
            env[f"screw head {name}"] = cyl_x(HEAD_D + 0.4, x, x + h + 0.3, y, z)
    env["hotend cables"] = box(*HOTEND_CABLES[0], *HOTEND_CABLES[1], *HOTEND_CABLES[2])
    env["X carriage"] = box(RIGHT_FACE_X, 200.0, CARRIAGE_Y, 80.0, 0.0, 100.0)
    env["X carriage plate"] = box(*CARRIAGE[0], *CARRIAGE[1], *CARRIAGE[2])
    env["BLTouch"] = cyl_z(BLT_BODY_D, BLT_EAR_Z - BLT_BODY_L, BLT_EAR_Z, BLT_X, BLT_Y)
    env["BLTouch ears"] = box(*BLT_EARS[0], *BLT_EARS[1], *BLT_EARS[2])
    env["Zero-Y bracket"] = box(*ZY_BRACKET[0], *ZY_BRACKET[1], *ZY_BRACKET[2])
    # The Sprite's top, under and behind the daughter board
    env["motor (front part)"] = box(*MOTOR_TOP[0], *MOTOR_TOP[1], LOWER_TOP_Z, SPRITE_TOP_Z)
    env["filament inlet"] = cyl_z(12.0, SPRITE_TOP_Z - 4.0, SPRITE_TOP_Z + 6.0, *FILAMENT)
    env["filament (straight up)"] = cyl_z(4.0, SPRITE_TOP_Z, 250.0, *FILAMENT)
    env["filament lever"] = box(*LEVER[0], *LEVER[1], *LEVER[2])
    return env


# ------------------------------------------------------------------------------------------------------------
# Layout: where the holder sits. It places the frame-U holder with a rotation about Z and a translation.
# ------------------------------------------------------------------------------------------------------------
def place(lay, m):
    return (m.rotate([0, 0, lay["rz"]]) if lay["rz"] else m).translate(list(lay["t"]))


def place_point(lay, p):
    a = np.radians(lay["rz"])
    r = np.array([[np.cos(a), -np.sin(a), 0], [np.sin(a), np.cos(a), 0], [0, 0, 1]])
    return r @ p + lay["t"]


def holder_mount_u(x0, x1, z0_p, z1_p):
    """Plate the holder's back face bolts to, in frame U (behind BACK_Y), with height slots and nut tunnels that
    are open at the top. z0_p/z1_p are heights in frame P."""
    dz = NOZZLE_PLATE_Z - N_Z
    yb = BACK_Y + T_INT
    cuts = []
    for x, z in (UP_H1, UP_H2):
        lo, hi = z + SLOT_TRAVEL[0], z + SLOT_TRAVEL[1]
        cuts.append(obround_y(M3, BACK_Y - 1, yb + 1, x, lo, hi))
        cuts.append(box(x - NUT_W / 2, x + NUT_W / 2, BACK_Y + INT_WEB, BACK_Y + INT_WEB + NUT_T, lo - 3.4, 200))
        cuts.append(box(x - 1.9, x + 1.9, yb - 0.01, yb + 2.0, lo - 2.0, hi + 2.0))
    return box(x0, x1, BACK_Y, yb, z0_p - dz, z1_p - dz), cuts


def screw_pad(name, d, x_to):
    """Lug from a screw's seat out to x_to, trimmed flat where it would stand in front of the heatsink fins."""
    y, z, x = RIGHT_SCREWS[name][:3]
    fins = box(-100, 300, HEATSINK[1][0] - 0.1, HEATSINK[1][1], HEATSINK[2][0], HEATSINK[2][1])
    return cyl_x(d, x, x_to, y, z) - fins


def zero_y_bracket_stl():
    """Brett's own bracket STL, if he put it in .cache/ (not committed), placed in frame P: its base sits on the
    Sprite's face (STL Z), its arm is the 5 mm in STL X, and the probe hole is at STL Y -99.5."""
    path = os.path.join(HERE, ".cache", "zero_y_bracket.stl")
    if not os.path.exists(path):
        return None
    m = load_stl(path)
    return m.transform([[0, 0, 1, ZY_FACE_X], [0, -1, 0, BLT_Y - 99.5], [1, 0, 0, BLT_EAR_Z + 70.0]])


def motor_carrier(lay):
    """Right side on the motor's four side holes (S1, S2, S5, S6); the BLTouch stays on its Zero-Y bracket. A plate
    on the holes rises to a deck over the bracket; the deck carries the plate the holder bolts to, behind the BLTouch.
    Prints upside down, deck on the bed. The back web stays out of the X carriage plate's assumed box (CARRIAGE)."""
    x_back = RIGHT_FACE_X + RELIEF
    ys = [RIGHT_SCREWS[n][0] for n in MOTOR_SCREWS]
    zs = [RIGHT_SCREWS[n][1] for n in MOTOR_SCREWS]
    y_front, y_plate = min(ys) - 5.5, ZY_BRACKET[1][0] - 1.0
    deck_z0, deck_z1 = MOTOR_DECK_Z
    y_rear = MOTOR_REAR_Y
    plate, cuts = holder_mount_u(END_OUT_X - 1.0, STOP_X + 4.0, INT_Z[0], deck_z1)
    x_low = max(ZY_BRACKET[0][1], BLT_EARS[0][1], HOTEND_CABLES[0][1]) + 0.5
    parts = [
        box(x_back, x_back + MOTOR_PLATE_T, y_front, y_plate, min(zs) - 5.0, deck_z1),        # plate on the motor
        box(x_back, X_HOLD_M, y_front, y_rear, deck_z0, deck_z1),     # deck over the bracket; it ends at the holder so
                                                                      # the raised holder, board and FPC pass it
        box(x_back, X_HOLD_M, y_rear - T_INT, y_rear, HOTEND_CABLES[2][1] + 0.5, deck_z1),     # back web, over the
        box(x_low, X_HOLD_M, y_rear - T_INT, y_rear, INT_Z[0], deck_z1),                       # cables, and beside them
        box(*DECK_TONGUE[0], DECK_TONGUE[1][0], y_front + 0.1, deck_z0, deck_z1),               # tongue for the tray
        place(lay, plate),
    ]
    for n in MOTOR_SCREWS:
        parts.append(screw_pad(n, MOTOR_PAD_D, x_back + 0.5)
                     - box(ZY_BRACKET[0][0] - 1, ZY_BRACKET[0][1], ZY_BRACKET[1][0] - 0.1, ZY_BRACKET[1][1],
                           *ZY_BRACKET[2]))
    body = union(parts)
    cuts = [place(lay, c) for c in cuts]
    for n in MOTOR_SCREWS:
        y, z, x = RIGHT_SCREWS[n][:3]
        cuts.append(cyl_x(M3, x - 1, x_back + MOTOR_PLATE_T + 1, y, z))
        cuts.append(cyl_x(6.5, x + LUG_T, x_back + MOTOR_PLATE_T + 1, y, z))                    # head + hex key
    cuts.append(box(-100, CARRIAGE[0][1] + 0.5, CARRIAGE[1][0] - 0.5, 100, CARRIAGE[2][0] - 0.5, CARRIAGE[2][1] + 0.5))
    # The deck over the BLTouch stays solid (it is the only link from the motor plate to the holder plate); the
    # probe's cable leaves sideways in the gap above the bracket's arm. Heat-set inserts take the daughter board's tray.
    for x, y in bracket_screws():
        cuts.append(cyl_z(INSERT_D, deck_z1 - INSERT_L - 1.0, deck_z1 + 1, x, y))
    return body - union(cuts)


def motor_layout_t():
    """Translation that places the holder (frame U) on the motor-hole carrier."""
    return np.array([X_HOLD_M - END_OUT_X, MOTOR_REAR_Y - T_INT - BACK_Y, NOZZLE_PLATE_Z - N_Z])


def ffc_riser():
    """Where the FFC leaves the interface board's connector, at the board's top edge."""
    return motor_layout_t() + [X_BB + PCB_T + FPC_CONN_T / 2, CY, BOARD_Z0 + BOARD_H]


def daughter_pose():
    """The daughter board's frame in P: origin at the tab end of its header edge, on the component face; unit vectors
    along u (toward J1), v (across, toward the JST edge) and n (up, out of the component face). The board lies flat
    on its tray, turned DB_ROT about Z, J1 aimed at the interface board's connector FFC_RUN away."""
    a = np.radians(DB_ROT)
    eu, ev, en = np.array([np.cos(a), np.sin(a), 0]), np.array([-np.sin(a), np.cos(a), 0]), np.array([0, 0, 1.0])
    z = MOTOR_DECK_Z[1] + BRK_T + DB_TAILS + 0.3 + DB_T                 # tray on the deck, board on the tray's pad
    o = ffc_riser()[:2] - (FFC_RUN + DB_H) * eu[:2] - sum(DB_J1[:2]) / 2 * ev[:2]
    return np.array([o[0], o[1], z]), eu, ev, en


def board_point(u, v, n):
    o, eu, ev, en = daughter_pose()
    return o + u * eu + v * ev + n * en


def obox(u, v, n):
    """Box (u0, u1), (v0, v1), (n0, n1) in the daughter board's frame, placed in P."""
    o, eu, ev, en = daughter_pose()
    return box(u[0], u[1], v[0], v[1], n[0], n[1]).transform(
        [[eu[0], ev[0], en[0], o[0]], [eu[1], ev[1], en[1], o[1]], [eu[2], ev[2], en[2], o[2]]])


def daughter_board_p():
    """The daughter board as mounted (frame P) and what plugs into it, as named keep-outs."""
    tails = (-DB_T - DB_TAILS, -DB_T)
    return {
        "daughter board": obox((DB_TAB[2], DB_H), (0, DB_W), (-DB_T, 0)) + obox((0, DB_TAB[2] + 0.01), DB_TAB[:2],
                                                                                (-DB_T, 0)),
        "daughter board parts": union([
            obox((DB_TAB[2] + 0.5, DB_J1[2]), (1.2, DB_W - 1.2), (0, DB_PARTS_H)),                # SMD parts
            obox((0.5, DB_TAB[2] + 0.6), (DB_TAB[0] + 0.5, DB_TAB[1] - 1.2), (0, DB_PARTS_H)),
            obox(DB_J1[2:], DB_J1[:2], (0, 2.5)),                                                  # J1
            obox(DB_HEADER[2:], (1.0, 8.5), tails),                                                # header tails
            obox((DB_JST[2], DB_H - 0.5), (23.5, DB_W - 0.5), tails),                              # JST tails
        ]),
        "ribbon socket": obox(DB_HEADER[2:], DB_HEADER[:2], (0, IDC_H + 3.0)),
        "JST plug and lead": obox(DB_JST[2:], (DB_JST[0], DB_JST[1] + 10.0), (0, JST_H)),
    }


def bracket_screws():
    """(X, Y) of the tray's two M3 x 6 screws: the ear's on the deck's tongue, and the gate past the board's J1 end."""
    return [BRK_EAR_SCREW, tuple(board_point(*DB_GATE, 0.0)[:2])]


def screw_heads():
    z = MOTOR_DECK_Z[1] + BRK_T
    return union([cyl_z(SCREW_HEAD[0], z, z + SCREW_HEAD[1], x, y) for x, y in bracket_screws()])


def ffc_curve(dz, rise, n=36):
    """Centre line of the FFC, points and tangents, from the interface board's connector (holder dz up its slots) to
    the end of its straight lead into J1, with the arch's top `rise` above J1 (a quartic Bezier)."""
    eu = daughter_pose()[1]
    a = ffc_riser() + [0, 0, dz]
    e = board_point(DB_H, sum(DB_J1[:2]) / 2, 1.25) + FFC_LEAD * eu
    up, into, (mx, my) = FFC_ARCH
    m = (a + e) / 2 + [mx, my, 0]
    m[2] = e[2] + rise
    c = np.array([a, a + [0, 0, up], m, e + into * eu, e])
    s = np.linspace(0, 1, n + 1)[:, None]
    pts = sum(comb(4, i) * (1 - s) ** (4 - i) * s ** i * c[i] for i in range(5))
    tan = sum(comb(3, i) * (1 - s) ** (3 - i) * s ** i * (c[i + 1] - c[i]) for i in range(4))
    return pts, tan / np.linalg.norm(tan, axis=1)[:, None]


def ffc_length(dz, rise):
    pts = ffc_curve(dz, rise)[0]
    return np.linalg.norm(np.diff(pts, axis=0), axis=1).sum() + FFC_LEAD + 2 * FFC_PLUG


def ffc_path(lay, dz=0.0):
    """The kit FFC from the interface board's connector (holder dz up its slots) to J1, as thin slabs in P; the length
    the route needs with no arch; and the arch's top. It leaves the connector straight up, arches over the deck (left
    of the cartridge, which lifts out past it) and runs straight into J1, twisting DB_ROT on the way; the kit cable's
    slack sets the arch's height. A bend plus a twist keeps upstream's contact side and pin order."""
    need = ffc_length(dz, 0.0)
    lo, hi = 0.0, 80.0
    if need < FFC_KIT_L:
        for _ in range(30):
            mid = (lo + hi) / 2
            lo, hi = (mid, hi) if ffc_length(dz, mid) < FFC_KIT_L else (lo, mid)
    pts, tan = ffc_curve(dz, lo)
    arc = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(pts, axis=0), axis=1))])
    o, eu, ev, en = daughter_pose()

    def slab(p, d, w):
        a = np.cross(d, w)
        return box(-FFC_W / 2, FFC_W / 2, -0.15, 0.15, -0.01, 0.01).transform(
            [[w[0], a[0], d[0], p[0]], [w[1], a[1], d[1], p[1]], [w[2], a[2], d[2], p[2]]])
    slabs = []
    for p, d, f in zip(pts, tan, arc / arc[-1]):
        t = np.radians(DB_ROT) * f                    # twist spread evenly along the cable
        w = np.array([-np.sin(t), np.cos(t), 0.0])
        w = w - w.dot(d) * d
        slabs.append(slab(p, d, w / np.linalg.norm(w)))
    j1 = board_point(DB_H, sum(DB_J1[:2]) / 2, 1.25)
    parts = [mf.Manifold.batch_hull([slabs[i], slabs[i + 1]]) for i in range(len(slabs) - 1)]
    parts.append(mf.Manifold.batch_hull([slabs[-1], slab(j1, -eu, ev)]))
    return parts, need, pts[:, 2].max()


def daughter_bracket(lay):
    """Tray for the daughter board, flat on the deck and reaching over the Sprite's motor. The board slides in from
    its J1 end along two rails (a wall with a lip over each long edge; the back one stops short of the JST) to a stop
    at its tab end, and rests on a pad clear of its through-hole tails. Two M3 x 6 screws go into heat-set inserts:
    one through an ear on the deck's tongue, one through a tab past the board's J1 end, whose head keeps the board in.
    Prints flat, tray down."""
    c = BRK_CLEAR
    n_hi = -(DB_T + DB_TAILS + 0.3)
    n_lo, u0, u1 = n_hi - BRK_T, -c - BRK_LIP, DB_H + 0.5
    ub = DB_JST[2] - 1.5
    r = SCREW_HEAD[0] / 2 + 1.0
    lo, hi, over = BRK_RAIL
    parts = [
        obox((u0, u1), (-c - BRK_LIP, DB_W + c + BRK_LIP), (n_lo, n_hi)),                     # tray
        obox((u0, u1), (-c - BRK_LIP, -c), (n_hi - 0.01, hi)),                                 # front wall
        obox((u0, u1), (-c - 0.01, over), (lo, hi)),                                            # front rail
        obox((u0, ub), (DB_W + c, DB_W + c + BRK_LIP), (n_hi - 0.01, hi)),                      # back wall
        obox((u0, ub), (DB_W - over, DB_W + c + 0.01), (lo, hi)),                               # back rail
        obox((u0, -c), DB_TAB[:2], (n_hi - 0.01, hi)),                                          # stop at the tab end
        obox((u0, DB_H - 0.5), (11.0, 21.0), (n_hi - 0.01, -DB_T)),                             # pad
        obox((u1 - 0.01, DB_GATE[0] + r), (DB_GATE[1] - r, DB_GATE[1] + r), (n_lo, n_hi)),      # tab for the gate
    ]
    z_deck = MOTOR_DECK_Z[1]
    ear = box(*DECK_TONGUE[0], DECK_TONGUE[1][0], -30.0, z_deck, z_deck + BRK_T) - obox(
        (-100, 100), (-c - BRK_LIP + 0.01, 100), (-50, 50))                                     # in front of the tray
    body = union(parts + [ear])
    for x, y in bracket_screws():
        body = body - cyl_z(M3, z_deck - 1, z_deck + BRK_T + 1, x, y)
    return body


def coupon_motor_side(cm):
    """Motor-hole carrier cut below the deck and in front of the back web: the plate on the four holes, to check the
    hole pattern and the pads."""
    return cm ^ box(-100, RIGHT_FACE_X + RELIEF + MOTOR_PLATE_T + 0.01, -100, 0, -10, MOTOR_DECK_Z[0] - 0.01)


def build_layout():
    """The holder on the motor-hole carrier, with the daughter board's tray, and the toolhead around them."""
    lay = dict(key="right_y_motor", title="Right side on the motor's side holes, BLTouch unchanged, ink passes along Y",
               rz=0.0, axis="Y", env=toolhead_env(), t=motor_layout_t(), probe=(BLT_X, BLT_Y),
               stl="side_carrier_motor_ypass.stl")
    lay["carrier"] = motor_carrier(lay)
    lay["bracket"] = daughter_bracket(lay)
    lay["daughter"] = daughter_board_p()
    return lay


# ------------------------------------------------------------------------------------------------------------
# Right end of the X gantry (frame P with the toolhead at the wipe position): main-board cradle and cartridge wiper
# ------------------------------------------------------------------------------------------------------------
def tens_box():
    return (TENS_X0, TENS_X0 + TENS_L), (TENS_Y0, TENS_Y0 + TENS_D), (TENS_Z0, TENS_Z0 + TENS_H)


def gantry_env():
    (x0, x1), (y0, y1), (z0, z1) = tens_box()
    return {
        "tensioner housing": box(x0, x1, y0, y1, z0, z1),
        "X beam and rail": box(x0 - 300, x0, CARRIAGE_Y, y0 + 23.5, z0 + 0.5, z1 - 0.5),
        "blue knob": cyl_x(KNOB_D, x1, x1 + KNOB_L, (y0 + y1) / 2, (z0 + z1) / 2),
        "Z carriage plate + top wheel nut": box(x0 - 45, x0 + ROLLER_X1, y0 + ROLLER_Y0, y0 + 40, z0 - 15, z1 + 45),
        "lower Z wheel nut and bolt": cyl_y(WHEEL_NUT[2], y0 - WHEEL_NUT[3], y0 + ROLLER_Y0, x0 + WHEEL_NUT[0],
                                            z0 - WHEEL_NUT[1]),
        "right Z upright": box(x0 - 41.4, x0 - 1.4, y0 + 30, y0 + 70, -60, 300),
    }


def clamp_front_y():
    return TENS_Y0 - CLAMP_T


def gantry_clamp():
    """Saddle over the tensioner housing with a cheek down each face. The housing's own front screw locates it (slotted
    so it slides to centre the sponge), two M3 screws under the housing clamp the cheeks, and heat-set inserts take the
    cradle (top) and the wiper arm (front). Prints standing on its right end."""
    (x0, x1), (y0, y1), (z0, z1) = tens_box()
    yf, zt, zb = clamp_front_y(), z1 + SADDLE_T, z0 - CLAMP_DROP
    body = union([
        box(x0 + 1, x1, yf, y1 + CLAMP_T, z1, zt),             # saddle
        box(x0 + 1, x1, yf, y0, z0, zt),                       # front cheek
        box(x0 + 18, x1, yf, y0, zb, z0 + 0.01),               # front cheek below the housing, right of the wheel nut
        box(x0 + 24, x1, y1, y1 + CLAMP_T, zb, zt),            # back cheek, right of the Z carriage plate
    ]) - box(x0, x0 + ROLLER_X1 + 1, (y0 + y1) / 2 - 4.5, y1 + CLAMP_T + 1, z1 - 1, zt + 1)   # Z carriage plate
    yc = (y0 + y1) / 2
    sx, sz = x0 + TENS_SCREW[0], z0 + TENS_SCREW[1]
    c = mf.CrossSection.circle(TENS_SCREW[2] / 2, SEG)
    cuts = [
        box(x0 + TENS_SLOT[0] - 2, x0 + TENS_SLOT[1] + 2, yc - 4.5, yc + 4.5, z1 - 1, zt + 1),   # over the idler slot
        prism_y(mf.CrossSection.batch_hull([c.translate([sx - SCREW_SLIDE, sz]), c.translate([sx + SCREW_SLIDE, sz])]),
                yf - 1, y0 + 1),
    ]
    for x in CLAMP_SCREW_X:
        cx, cz = x0 + x, z0 - CLAMP_DROP / 2
        cuts += [cyl_y(M3, yf - 1, y1 + CLAMP_T + 1, cx, cz),
                 cyl_y(6.5, yf - 1, yf + 3.3, cx, cz),                                      # socket head, flush
                 mf.Manifold.cylinder(2.7, 3.35, 3.35, 6).rotate([-90, 0, 0]).translate([cx, y1 + CLAMP_T - 2.6, cz])]
    for z in WIPER_INSERT_Z:
        cuts.append(cyl_y(INSERT_D, yf - 1, yf + INSERT_L + 0.5, x0 + WIPER_X, z))
    for x, dy in CRADLE_INSERTS:
        cuts.append(cyl_z(INSERT_D, zt - INSERT_L - 0.5, zt + 1, x0 + x, yf + dy))
    return body - union(cuts)


def case_offsets():
    """Case frame (x, y, z: floor at z 0, lid face at z CASE_T) to frame P is (x + ox, oy - z, y + oz)."""
    ox = TENS_X0 + CASE_LEFT - CASE_X[0]
    oy = clamp_front_y() + CASE_T                    # lid face flush with the clamp's front face
    oz = TENS_Z0 + TENS_H + SADDLE_T + FLANGE_T - CASE_Y[0]
    return ox, oy, oz


def case_point(x, y, z=0.0):
    """A point in the case frame, placed in P."""
    ox, oy, oz = case_offsets()
    return np.array([x + ox, oy - z, y + oz])


def case_frame(m):
    """Place a mesh drawn in the case frame (upstream's STL coordinates) in P."""
    ox, oy, oz = case_offsets()
    return m.transform([[1, 0, 0, ox], [0, 0, -1, oy], [0, 1, 0, oz]])


def hex_y(af, y0, y1, x, z):
    """Hexagonal prism along Y with a corner along X (flats top and bottom), like the case's nut pockets."""
    return prism_y(mf.CrossSection.circle(af / np.sqrt(3), 6).translate([x, z]), y0, y1)


def case_model():
    """The assembled case as a block, with the three nut pockets in its back."""
    oy = case_offsets()[1]
    pockets = [hex_y(CASE_NUT_AF, oy - CASE_NUT_D, oy + 0.01, case_point(x, y)[0], case_point(x, y)[2])
               for x, y in CASE_NUTS]
    return case_frame(cs(CASE_OUTLINE).extrude(CASE_T)) - union(pockets)


def case_pegs():
    """Hex pegs, chamfered at the tip, that fill the case's nut pockets."""
    oy = case_offsets()[1]
    pegs = []
    for x, y in CASE_NUTS:
        px, _, pz = case_point(x, y)
        pegs.append(mf.Manifold.batch_hull([hex_y(PEG_AF, oy - PEG_H + 0.5, oy + 0.01, px, pz),
                                            hex_y(PEG_AF - 1.0, oy - PEG_H, oy - PEG_H + 0.01, px, pz)]))
    return union(pegs)


def case_insert_holes():
    """Holes for the case screws' heat-set inserts, pressed in from the cradle's back face (so the screw's pull seats
    each insert deeper instead of drawing it out), with M3 clearance on through the post and peg."""
    oy, yb = case_offsets()[1], cradle_frame()[2]
    holes = []
    for x, y in CASE_NUTS:
        px, _, pz = case_point(x, y)
        holes += [cyl_y(INSERT_D, yb - INSERT_L - 0.5, yb + 1, px, pz), cyl_y(M3, oy - PEG_H - 1, yb + 1, px, pz)]
    return union(holes)


def tie_lug(x0, x1, y0, y1, zc, xm=None):
    """Block with a 2 x 4.5 mm tunnel along Y for a cable tie, on a wall face between x0 and x1 (tunnel centred on xm,
    default the middle)."""
    xm = (x0 + x1) / 2 if xm is None else xm
    return box(x0, x1, y0, y1, zc - 4.0, zc + 4.0), box(xm - 1.0, xm + 1.0, y0 - 1, y1 + 1, zc - 2.25, zc + 2.25)


def cradle_frame():
    """The cradle's outline values: saddle top, case bottom edge, back face, the case screws (A, B, C) and the band's
    X range."""
    zf = TENS_Z0 + TENS_H + SADDLE_T
    oy = case_offsets()[1]
    pts = [case_point(x, y) for x, y in CASE_NUTS]
    cols = sorted({round(x / 5.0) for x, _ in CRADLE_INSERTS})
    pads = [(min(x for x, _ in CRADLE_INSERTS if round(x / 5.0) == c) + TENS_X0 - 4.75,
             max(x for x, _ in CRADLE_INSERTS if round(x / 5.0) == c) + TENS_X0 + 4.75) for c in cols]
    xl = min(pads[0][0], pts[0][0] - POST_R, pts[2][0] - POST_R)
    xr = max(pads[-1][1], pts[1][0] + POST_R)
    return zf, zf + FLANGE_T, oy + CRADLE_T, pts, pads, xl, xr


def cradle_ties():
    """Cable-tie lugs, as (lug, tunnel): the ribbon's on the left post, the side USB-C lead's right of the band. Each
    tunnel runs along Y 1 mm outside the case's outline, so a tie passes the case's side with the case fitted."""
    ox, oy, _ = case_offsets()
    zf, zc, yb, (a, _, c), _, _, xr = cradle_frame()
    case_l, case_r = CASE_X[0] + ox, CASE_X[1] + ox
    z_rib = zc + 50.0
    x_post = a[0] + (c[0] - a[0]) * (z_rib - a[2]) / (c[2] - a[2]) - POST_R     # left post's left edge there
    return [tie_lug(case_l - 4.5, x_post + 0.5, oy, yb, z_rib, xm=case_l - 2.0),            # ribbon
            tie_lug(xr - 0.5, case_r + 4.5, oy, yb, zf + 4.0, xm=case_r + 2.0)]             # side USB-C lead


def mb_cradle():
    """Two posts behind upstream's case, bolted to it through the three M3 nut pockets in its back. Hex pegs fill the
    pockets, and the main board's screws, made longer, run on through the pegs into M3 x 4 brass heat-set inserts
    pressed into the posts from the back. A low band joins the posts' feet; two pads under the case take four M3
    screws (button or countersunk heads, flush) into the saddle's inserts. Small lugs take cable ties: the ribbon on
    the left, the side USB-C lead on the right. Prints lying on its back."""
    oy = case_offsets()[1]
    zf, zc, yb, ((ax, _, az), (bx, _, bz), (cx, _, cz)), pads, xl, xr = cradle_frame()

    def circle(x, z):
        return mf.CrossSection.circle(POST_R, SEG).translate([x, z])

    def foot(x):
        return mf.CrossSection.square([2 * POST_R, 1.0]).translate([x - POST_R, zf])

    section = mf.CrossSection.batch_boolean([
        mf.CrossSection.square([xr - xl, BAND_H]).translate([xl, zf]),                        # band
        mf.CrossSection.batch_hull([circle(ax, az), circle(cx, cz), foot(ax)]),               # left post (A, C)
        mf.CrossSection.batch_hull([circle(bx, bz), foot(bx)]),                               # right post (B)
    ], mf.OpType.Add)
    ties = cradle_ties()
    body = union([prism_y(section, oy, yb), case_pegs()] + [lug for lug, _ in ties]
                 + [box(x0, x1, clamp_front_y() - 1.6, yb, zf, zc - 0.3) for x0, x1 in pads])   # pads (inserts)
    cuts = [tun for _, tun in ties] + [case_insert_holes()]
    for x, dy in CRADLE_INSERTS:
        px, py = TENS_X0 + x, clamp_front_y() + dy
        cuts += [cyl_z(M3, zf - 1, zc + 1, px, py), cyl_z(6.5, zc - 2.3, zc + 1, px, py)]
    return body - union(cuts)


def snout_at_xmax(lay, x_c=X_C):
    t = lay["t"]
    return x_c + t[0], x_c + SNOUT_LEN + t[0], CY - SNOUT_W / 2 + t[1], CY + SNOUT_W / 2 + t[1]


def wipe_zone(lay, x_c=X_C):
    """Cup pocket (x0, x1, y0, y1) at the wipe position: from just left of the nozzle columns to past the snout's far end. The
    nozzles only reach it once the toolhead is beyond the bed; the snout's far end gets there a little earlier.
    x_c is where the holder puts the cartridge (ours X_C, upstream's UP_X_C), so each holder needs its own arm."""
    noz = place_point(lay, nozzle_u(x_c))
    sx0, sx1, sy0, sy1 = snout_at_xmax(lay, x_c)
    return noz[0] - NOZZLE_ARRAY_L / 2 - SPONGE_MARGIN, sx1 + 1.5, sy0, sy1


def sponge(zone):
    zx0, zx1, zy0, zy1 = zone
    return box(zx0 + 0.3, zx1 - 0.3, zy0 + 0.3, zy1 - 0.3, WIPE_TOP_Z - SPONGE_T, WIPE_TOP_Z)


def wiper_arm(zone):
    """Post on the clamp's front cheek (two slots, +/- ARM_SLOT in height) and a foot under the cartridge's path to a
    sponge cup under the snout at the wipe position. Prints standing on its foot."""
    sx0, sx1, sy0, sy1 = zone
    wall, xc, yb = 1.6, TENS_X0 + WIPER_X, clamp_front_y()
    yp, zf1 = yb - ARM_T, FOOT_Z0 + FOOT_T
    z_top = TENS_Z0 + TENS_H + SADDLE_T - ARM_SLOT - 0.5     # still under the cradle at the top of the slots
    body = union([
        box(xc - ARM_W / 2, xc + ARM_W / 2, yp, yb, FOOT_Z0, z_top),                       # post
        box(xc - ARM_W / 2, xc + ARM_W / 2, sy1, yb, FOOT_Z0, zf1),                        # foot
        box(sx0 - wall, sx1 + wall, sy0 - wall, sy1 + wall, FOOT_Z0, CUP_RIM_Z),           # cup
        prism_x(cs([(yp + 0.01, zf1 - 0.01), (yp + 0.01, zf1 + 5.0), (yp - 12.0, zf1 - 0.01)]), xc - 2.0, xc + 2.0),
    ])
    cuts = [box(sx0, sx1, sy0, sy1, WIPE_TOP_Z - SPONGE_T, CUP_RIM_Z + 1)]
    for z in WIPER_INSERT_Z:
        cuts.append(obround_y(M3, yp - 1, yb + 1, xc, z - ARM_SLOT, z + ARM_SLOT))
    return body - union(cuts)


def coupon_gantry_clamp(clamp):
    """The clamp's right-hand 12 mm: checks the housing's depth and height and one clamp screw."""
    x1 = TENS_X0 + TENS_L
    return clamp ^ box(x1 - 12.0, x1 + 1, -100, 200, -100, 200)


# ------------------------------------------------------------------------------------------------------------
# Upstream holder (optional, never committed)
# ------------------------------------------------------------------------------------------------------------
def upstream_cache(name="upstream_cartridge_holder.stl"):
    return os.path.join(HERE, ".cache", name)


# Cache name: (path in upstream's repo at UP_COMMIT, size)
UP_FILES = {"upstream_cartridge_holder.stl": (UP_PATH, UP_SIZE),
            "upstream_mb_base.stl": ("STL/MB_Case/MB_Base.stl", 169684)}


def fetch_upstream():
    for name, (path, size) in UP_FILES.items():
        dst = upstream_cache(name)
        if os.path.exists(dst):
            continue
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        url = f"https://raw.githubusercontent.com/cooljjj33/PolyDye/{UP_COMMIT}/{path.replace(' ', '%20')}"
        print(f"downloading {url}")
        urllib.request.urlretrieve(url, dst)
        if os.path.getsize(dst) != size:
            os.remove(dst)
            raise SystemExit(f"unexpected size for {url}")


def load_stl(path):
    import trimesh
    t = trimesh.load(path, force="mesh")
    return mf.Manifold(mf.Mesh(vert_properties=np.asarray(t.vertices, np.float32),
                               tri_verts=np.asarray(t.faces, np.uint32)))


# ------------------------------------------------------------------------------------------------------------
# Output
# ------------------------------------------------------------------------------------------------------------
# Everything to print goes to ToTest/. stl/ keeps only the wiper arm for upstream's holder, the fallback holder.
TO_TEST = {
    "fit_motor_side.stl", "fit_gantry_clamp.stl", "fit_holder_interface.stl", "fit_holder_ring.stl",
    "side_carrier_motor_ypass.stl", "polydye_holder.stl", "height_gauges.stl",
    "pogo_shims.stl", "gantry_clamp.stl", "mb_cradle.stl", "wiper_arm.stl", "daughter_bracket.stl",
}


def write_stl(m, name):
    import trimesh
    mesh = m.to_mesh()
    t = trimesh.Trimesh(vertices=np.asarray(mesh.vert_properties)[:, :3], faces=np.asarray(mesh.tri_verts))
    path = os.path.join(HERE, "ToTest" if name in TO_TEST else "stl", name)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    t.export(path)
    return path


def render(items, path, views, title):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from mpl_toolkits.mplot3d.art3d import Poly3DCollection

    tris, cols = [], []
    light = np.array([0.35, -0.55, 0.75])
    light /= np.linalg.norm(light)
    for m, rgb, alpha in items:
        mesh = m.to_mesh()
        v = np.asarray(mesh.vert_properties)[:, :3]
        t = v[np.asarray(mesh.tri_verts)]
        n = np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0])
        n /= np.linalg.norm(n, axis=1, keepdims=True) + 1e-12
        shade = 0.45 + 0.55 * np.abs(n @ light)
        tris.append(t)
        cols.append(np.c_[np.outer(shade, rgb), np.full(len(t), alpha)])
    tris, cols = np.concatenate(tris), np.concatenate(cols)
    lo, hi = tris.reshape(-1, 3).min(0), tris.reshape(-1, 3).max(0)
    c, r = (lo + hi) / 2, (hi - lo).max() / 2 * 1.02
    fig = plt.figure(figsize=(5.2 * len(views), 5.4))
    for i, (label, elev, azim) in enumerate(views):
        ax = fig.add_subplot(1, len(views), i + 1, projection="3d", proj_type="ortho")
        ax.add_collection3d(Poly3DCollection(tris, facecolors=cols, edgecolors=(0, 0, 0, 0.06), linewidths=0.15))
        ax.set_xlim(c[0] - r, c[0] + r)
        ax.set_ylim(c[1] - r, c[1] + r)
        ax.set_zlim(c[2] - r, c[2] + r)
        ax.set_box_aspect((1, 1, 1))
        ax.view_init(elev, azim)
        ax.set_xlabel("X")
        ax.set_ylabel("Y")
        ax.set_zlabel("Z")
        ax.tick_params(labelsize=6)
        ax.set_title(label, fontsize=9)
    fig.suptitle(title, fontsize=10)
    fig.tight_layout()
    os.makedirs(os.path.dirname(path), exist_ok=True)
    fig.savefig(path, dpi=85)
    plt.close(fig)


# ------------------------------------------------------------------------------------------------------------
# Checks
# ------------------------------------------------------------------------------------------------------------
class Checks:
    def __init__(self):
        self.failed = 0

    def __call__(self, name, ok, detail=""):
        self.failed += not ok
        print(f"  {'OK  ' if ok else 'FAIL'} {name}{': ' + detail if detail else ''}")


def overlap(a, b):
    return (a ^ b).volume()


def inkable(off):
    """Bed area the cartridge nozzles can reach, given the stepper travel."""
    xs = (max(0.0, STEPPER_X[0] + off[0]), min(BED_X, STEPPER_X[1] + off[0]))
    ys = (max(0.0, STEPPER_Y[0] + off[1]), min(BED_Y, STEPPER_Y[1] + off[1]))
    return xs, ys


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--fetch-upstream", action="store_true", help="download upstream's Cartridge Holder for the checks")
    ap.add_argument("--no-render", action="store_true", help="skip the preview images")
    args = ap.parse_args(argv)
    if args.fetch_upstream:
        fetch_upstream()
    up_u = load_stl(upstream_cache()) if os.path.exists(upstream_cache()) else None
    mb_base = upstream_cache("upstream_mb_base.stl")
    base_u = load_stl(mb_base) if os.path.exists(mb_base) else None
    hold_u, cart_u, board = holder_body(), cartridge_u(), board_u()
    lay = build_layout()
    ck = Checks()

    print("Holder")
    lo, hi = bounds(hold_u)
    ck("polydye_holder is one solid", len(hold_u.decompose()) == 1,
       f"{(hi - lo).round(1)} mm, {hold_u.volume() / 1000:.1f} cm3 (~{hold_u.volume() / 1000 * PETG * 0.6:.0f} g printed)")
    ck("cartridge fits our holder", overlap(cart_u, hold_u) < 0.5, f"{overlap(cart_u, hold_u):.2f} mm3")
    ck("interface board fits its channel", overlap(board, hold_u) < 0.5, f"{overlap(board, hold_u):.2f} mm3")
    ledge = X_C - 0.3 - LEDGE_X0
    ck("ledges keep the board out of the cartridge pocket", ledge >= 0.8 and POGO_WIN_W < BOARD_W - 2.0,
       f"{ledge:.2f} mm thick, {(BOARD_W - POGO_WIN_W) / 2:.1f} mm overlap each side")
    for name, (x, z) in (("left", UP_H1), ("right", UP_H2)):
        v = overlap(hold_u, cyl_y(6.0, FRONT_OUT_Y - 1, CAV_Y[1], x, z))
        ck(f"socket head and hex key reach the {name} holder bolt from the front", v < 0.5, f"{v:.2f} mm3 in the way")
    ck("pogo window covers the pins", BOARD_Z0 + 1.0 <= POGO_Z[0] and POGO_Z[1] <= END_TOP_Z,
       f"window Z {BOARD_Z0 + 1:.1f}..{END_TOP_Z:.1f}, pins {POGO_Z[0]}..{POGO_Z[1]}, "
       f"board to cartridge {X_C - X_BB - PCB_T:.2f} mm")
    lip_over = LIP - 0.3
    strain = 1.5 * TONGUE_T * lip_over / (N_Z + CART_H + 2.15 - TONGUE_FREE_Z) ** 2
    ck("snap tongues hook the rim, beam strain < 1.5 %", lip_over >= 1.0 and strain < 0.015,
       f"lip over rim {lip_over:.1f} mm, strain {strain * 100:.2f} %")
    dz = NOZZLE_PLATE_Z - N_Z
    ck("cartridge nozzle plate 1.0-1.5 mm above the hotend nozzle tip", 1.0 <= nozzle_u()[2] + dz <= 1.5,
       f"{nozzle_u()[2] + dz:.2f} mm")
    ck("holder underside above the cartridge nozzle plate", Z_BOT > N_Z, f"{Z_BOT - N_Z:.2f} mm above it")
    err = (-min(SLOT_TRAVEL[1], INT_Z[0] - 0.5), -SLOT_TRAVEL[0])
    print(f"  ..  holder height adjusts {SLOT_TRAVEL[0]:+.0f}/{SLOT_TRAVEL[1]:+.0f} mm on its slots, which absorbs "
          f"a height error of {err[0]:+.1f}..{err[1]:+.1f} mm in the carrier's anchor (M14)")

    if up_u is not None:
        print("Upstream Cartridge Holder (.cache, not committed)")
        lo, hi = bounds(up_u)
        ck("upstream STL is the expected part", np.allclose(hi - lo, [55.03, 40.57, 43.92], atol=0.05),
           f"{(hi - lo).round(2)}")
        for name, (x, z) in (("left", UP_H1), ("right", UP_H2)):
            empty = overlap(up_u, cyl_y(2.4, BACK_Y - 9, BACK_Y + 1, x, z))
            solid = overlap(up_u, cyl_y(2.4, BACK_Y - 9, BACK_Y + 1, x + 4.0, z))
            ck(f"upstream {name} bolt hole at X {x}, Z {z}", empty < 0.5 < solid, f"{empty:.1f} / {solid:.1f} mm3")
        tabs = box(5.4, 22.7, -45, -36, 17, 45) + box(5.4, 22.7, -13, -5, 17, 45) + box(-10.5, -7.0, -42, -7, 40.5, 44)
        rest = overlap(up_u - tabs, cartridge_u(UP_X_C))
        ck("cartridge model sits in upstream's holder (apart from its spring tabs and top lips)", rest < 5.0,
           f"{rest:.1f} mm3 elsewhere, {overlap(up_u ^ tabs, cartridge_u(UP_X_C)):.0f} mm3 in the tabs")
        print(f"  ..  upstream: {(hi - lo).round(1)} mm, {up_u.volume() / 1000:.1f} cm3, "
              f"underside {lo[2] - N_Z:+.2f} mm from the nozzle plate; our cartridge sits {X_C - UP_X_C:+.1f} mm in X")

    print(f"Carrier and holder: {lay['title']}")
    car, env = lay["carrier"], lay["env"]
    hold, cart, noz = place(lay, hold_u), place(lay, cart_u), place_point(lay, nozzle_u())
    lo, hi = bounds(car)
    ck(f"{lay['stl'][:-4]} is one solid", len(car.decompose()) == 1,
       f"{(hi - lo).round(1)} mm, {car.volume() / 1000:.1f} cm3 (~{car.volume() / 1000 * PETG * 0.6:.0f} g printed)")
    for n, e in env.items():
        ck(f"carrier clear of {n}", overlap(car, e) < 0.5, f"{overlap(car, e):.1f} mm3")
    hit = {n: overlap(hold + cart, e) for n, e in env.items()}
    worst = max(hit, key=hit.get)
    ck("holder + cartridge clear of the toolhead", hit[worst] < 0.5, f"worst: {worst} {hit[worst]:.1f} mm3")
    ck("holder clear of the carrier (face contact only)", overlap(hold, car) < 0.5, f"{overlap(hold, car):.2f} mm3")
    travel = np.arange(SLOT_TRAVEL[0], SLOT_TRAVEL[1] + 0.01, 1.5)
    v = max(overlap(hold.translate([0, 0, s]), car) for s in travel)
    ck(f"holder slides its {SLOT_TRAVEL[0]:+.0f}/{SLOT_TRAVEL[1]:+.0f} mm slot travel clear of the carrier",
       v < 0.5, f"{v:.1f} mm3")
    v = overlap(place(lay, board_travel_u()), car)
    ck("interface board, FPC connector and cable room clear the carrier over that travel", v < 0.5,
       f"{v:.1f} mm3, {car.min_gap(place(lay, board), 10.0):.1f} mm from the board at nominal")
    if up_u is not None:
        up = place(lay, up_u)
        v = overlap(up, car) + sum(overlap(up, e) for e in env.values())
        ck("upstream's holder fits this carrier too", v < 0.5, f"{v:.2f} mm3")
        v = max(overlap(up.translate([0, 0, s]), car) for s in travel)
        ck("upstream's holder slides the slot travel too", v < 0.5, f"{v:.1f} mm3")
    low = min(lo[2], bounds(hold)[0][2])
    ck("mount at least 1.5 mm above the bed with the nozzle on it", low >= 1.5, f"{low:.2f} mm")
    lift = max(overlap(car, cart.translate([0, 0, h])) for h in np.arange(0.0, 60.1, 2.0))
    ck("cartridge lifts straight out of the holder past the carrier", lift < 0.5, f"{lift:.1f} mm3")
    x1 = X_HOLD_M - 1.01
    air = box(RIGHT_FACE_X + 0.01, x1, *HEATSINK[1], HEATSINK[2][0], HEATSINK[2][1])
    ck("heatsink air gap kept clear", overlap(car, air) < 0.5,
       f"{x1 - RIGHT_FACE_X:.0f} mm beside the fins, {overlap(car, air):.1f} mm3 in it")
    zyb = zero_y_bracket_stl()
    if zyb is None:
        print("  ..  Brett's Zero-Y bracket STL not in .cache: checked against its keep-out box only")
    else:
        inside = (zyb - env["Zero-Y bracket"]).volume()
        ck("Brett's Zero-Y bracket STL sits inside its keep-out box", inside < 0.5, f"{inside:.1f} mm3 outside")
        gap = car.min_gap(zyb, 10.0)
        ck("carrier clears Brett's bracket (STL) by 0.5 mm or more", gap >= 0.5, f"{gap:.2f} mm")
    y_link = (ZY_BRACKET[1][0] - 1.0, MOTOR_REAR_Y - T_INT)
    neck = min((car ^ box(-100, 300, y - 0.25, y + 0.25, -100, 200)).volume() / 0.5
               for y in np.arange(y_link[0], y_link[1] + 0.01, 0.5))
    ck("deck over the BLTouch: narrowest section from the motor plate to the holder plate >= 100 mm2",
       neck >= 100.0, f"{neck:.0f} mm2")
    br, dbp = lay["bracket"], lay["daughter"]
    db_all = union(list(dbp.values()))
    lo_s, hi_s = bounds(br)
    ck("daughter_bracket is one solid", len(br.decompose()) == 1,
       f"{(hi_s - lo_s).round(1)} mm, {br.volume() / 1000:.1f} cm3")
    ck("bracket sits on the deck (face contact only)", overlap(br, car) < 0.5, f"{overlap(br, car):.2f} mm3")
    v = max(overlap(m, br) + overlap(m, car) for m in dbp.values())
    ck("daughter board and its plugs fit the bracket, clear of the carrier", v < 0.5, f"{v:.2f} mm3")
    held = br ^ obox((-100, 100), (-100, 100), (-DB_T + 0.01, 50))       # walls, rails and stop, not the pad
    gap = held.min_gap(dbp["daughter board"] + dbp["daughter board parts"], 5.0)
    ck("board slides in its rails with clearance (>= 0.3 mm, for the board's thickness tolerance)",
       gap >= 0.299, f"{gap:.2f} mm")
    slid = union([dbp["daughter board"], dbp["daughter board parts"],
                  obox(DB_JST[2:], DB_JST[:2], (0, JST_H))])                     # plugs out, JST housing on
    blockers = union([br, car, hold, cart] + list(env.values()))
    v = max(overlap(blockers, slid.translate(list(s * daughter_pose()[1])))
            for s in np.arange(1.0, DB_H + 1.1, 1.0))
    ck("board slides in from its J1 end (plugs out), clear of the tray, holder, cartridge and Sprite",
       v < 0.5, f"{v:.2f} mm3")
    heads = screw_heads()
    gap = heads.min_gap(db_all, 5.0)
    ck("gate screw's head keeps the board in, clear of it (>= 0.15 mm)",
       gap >= 0.149 and overlap(heads, slid.translate(list(daughter_pose()[1]))) > 0.5, f"{gap:.2f} mm")
    z_h = MOTOR_DECK_Z[1] + BRK_T
    reach = union([cyl_z(SCREW_HEAD[0] + 0.5, z_h, z_h + 20.0, x, y) for x, y in bracket_screws()])
    v = overlap(reach, union([db_all, br, car] + list(env.values())))
    ck("both tray screws go in and come out straight down, the gate screw with the board in place", v < 0.5,
       f"{v:.2f} mm3 in the way of the heads, 20 mm up")
    hit = {n: overlap(br + db_all + heads, e) for n, e in env.items()}
    worst = max(hit, key=hit.get)
    ck("bracket, screws and daughter board clear of the Sprite's top (motor, filament inlet, lever), the "
       "BLTouch and the X carriage", hit[worst] < 0.5, f"worst: {worst} {hit[worst]:.1f} mm3")
    gap = (br + db_all).min_gap(env["filament (straight up)"], 20.0) + 2.0
    ck(f"bracket and daughter board at least {FIL_GAP:.0f} mm from the filament", gap >= FIL_GAP - 0.05,
       f"{gap:.1f} mm")
    v = max(overlap((hold + cart).translate([0, 0, s]), br + db_all + heads) for s in travel)
    ck("holder and cartridge slide their slot travel clear of the bracket and daughter board", v < 0.5,
       f"{v:.1f} mm3")
    v = max(overlap(cart.translate([0, 0, h]), br + db_all + heads) for h in np.arange(0.0, 60.1, 2.0))
    ck("cartridge lifts straight out past the bracket and daughter board", v < 0.5, f"{v:.1f} mm3")
    need, tops = {}, {}
    for s in (SLOT_TRAVEL[0], 0.0, SLOT_TRAVEL[1]):
        legs, need[s], tops[s] = ffc_path(lay, s)
        f = union(legs)
        c_s = cart.translate([0, 0, s])
        v = (overlap(f, car) + overlap(f, br) + overlap(f, db_all) + overlap(f, heads)
             + overlap(f, (hold + cart).translate([0, 0, s])) + sum(overlap(f, e) for e in env.values()))
        gap = min(c_s.translate([0, 0, h]).min_gap(f, 5.0) for h in np.arange(0.0, 60.1, 2.0))
        ck(f"kit FFC clear of everything, and of the cartridge lifting out, holder {s:+.0f} mm",
           v < 0.5 and gap >= 0.2, f"{v:.2f} mm3; {gap:.2f} mm from the cartridge; arch top Z {tops[s]:.0f}")
    ck(f"the kit's {FFC_KIT_L:.0f} mm FFC reaches J1 over the holder's whole slot travel",
       max(need.values()) <= FFC_KIT_L,
       f"the route needs {need[0.0]:.0f} mm at nominal ({need[SLOT_TRAVEL[0]]:.0f} at the bottom of the "
       f"slots); the rest arches over the deck, twisting {DB_ROT:.0f} degrees")
    xs, ys = inkable(noz)
    share = (xs[1] - xs[0]) * (ys[1] - ys[0]) / (BED_X * BED_Y) * 100
    pxs, pys = inkable(lay["probe"])
    hb, ht = bounds(hold + cart)
    print(f"  ..  ink pass axis {lay['axis']}; cartridge nozzles at X {noz[0]:+.1f}, Y {noz[1]:+.1f} mm "
          f"from the hotend nozzle")
    print(f"  ..  inkable X {xs[0]:.0f}..{xs[1]:.0f}, Y {ys[0]:.0f}..{ys[1]:.0f} ({share:.0f} % of the "
          f"{BED_X:.0f} x {BED_Y:.0f} print area); BLTouch at {lay['probe'][0]:+.1f}, {lay['probe'][1]:+.1f} "
          f"probes X {pxs[0]:.0f}..{pxs[1]:.0f}, Y {pys[0]:.0f}..{pys[1]:.0f}")
    print(f"  ..  holder spans X {hb[0]:+.0f}..{ht[0]:+.0f}, Y {hb[1]:+.0f}..{ht[1]:+.0f} around the nozzle; "
          f"underside {bounds(hold)[0][2]:.1f} mm above its tip")

    print(f"Gantry end: main-board cradle and wiper (toolhead at the wipe position X {X_WIPE:.0f})")
    clamp, cradle, case = gantry_clamp(), mb_cradle(), case_model()
    genv = gantry_env()
    static = {"gantry_clamp": clamp, "mb_cradle": cradle, "main-board case": case}
    for n in ("gantry_clamp", "mb_cradle"):
        m = static[n]
        lo, hi = bounds(m)
        ck(f"{n} is one solid", len(m.decompose()) == 1,
           f"{(hi - lo).round(1)} mm, {m.volume() / 1000:.1f} cm3 (~{m.volume() / 1000 * PETG * 0.6:.0f} g printed)")
    for n, m in static.items():
        hit = {k: overlap(m, e) for k, e in genv.items()}
        worst = max(hit, key=hit.get)
        ck(f"{n} clear of the printer", hit[worst] < 0.5, f"worst: {worst} {hit[worst]:.1f} mm3")
    v = overlap(case, cradle) + overlap(case, clamp)
    ck("case sits on the cradle's pegs, clear of the rest of the cradle and the clamp", v < 0.5, f"{v:.2f} mm3")
    v = max(overlap(case.translate([0, -s, 0]), cradle) for s in np.arange(0.0, PEG_H + 1.01, 0.5))
    ck("case goes onto its pegs straight from the front", v < 0.5, f"{v:.2f} mm3")
    if base_u is not None:
        lo, hi = bounds(base_u)
        ck("upstream MB_Base STL is the expected part", np.allclose(hi - lo, [60.23, 89.15, 13.43], atol=0.05),
           f"{(hi - lo).round(2)}")
        base, pegs = case_frame(base_u), case_pegs()
        v, gap = overlap(base, pegs), pegs.min_gap(base, 2.0)
        ck("pegs fit the nut pockets of upstream's MB_Base.stl (>= 0.1 mm clearance)", v < 0.5 and gap >= 0.1,
           f"{v:.2f} mm3, {gap:.2f} mm")
        ck("MB_Base.stl sits flat against the posts", overlap(base, cradle) < 0.5, f"{overlap(base, cradle):.2f} mm3")
    tip = MB_SCREW_L - CASE_STANDOFF_Z - MB_PCB_T          # screw tip, behind the case's back face
    grip = min(tip, CRADLE_T) - (CRADLE_T - INSERT_L)      # thread in the insert, pressed flush with the back
    ck(f"M3 x {MB_SCREW_L:.0f} board screws use the inserts' whole thread and end within 0.5 mm of the cradle's back",
       grip >= INSERT_L - 0.01 and tip <= CRADLE_T + 0.5, f"{grip:.1f} mm of thread, tip {tip - CRADLE_T:+.1f} mm from "
       f"the back")
    shoulder = CRADLE_T - INSERT_L - 0.5
    for (x, y), name in zip(CASE_NUTS, ("bottom-left", "bottom-right", "top-left")):
        px, _, pz = case_point(x, y)
        yb = case_offsets()[1] + CRADLE_T
        ring = cyl_y(INSERT_D + 3.0, yb - INSERT_L - 0.5, yb, px, pz) - cyl_y(INSERT_D, yb - INSERT_L - 1, yb + 1, px, pz)
        v = ring.volume() - overlap(ring, cradle)
        ck(f"{name} case-screw insert: at least 1.5 mm of plastic round it, and a {shoulder:.1f} mm shoulder in front",
           v < 0.5 and shoulder >= 0.5, f"{v:.2f} mm3 missing")
    for (_, tun), name in zip(cradle_ties(), ("ribbon", "side USB-C lead")):
        (tx0, _, tz0), (tx1, _, tz1) = bounds(tun)
        path = box(tx0, tx1, clamp_front_y() - 10.0, case_offsets()[1] + CRADLE_T + 3.0, tz0, tz1)
        v = overlap(path, case) + overlap(path, cradle)
        ck(f"{name} tie's tunnel is open both ends, clear of the case", v < 0.5, f"{v:.2f} mm3 in the way")
    ck("cradle and clamp meet face to face only", overlap(cradle, clamp) < 0.5, f"{overlap(cradle, clamp):.2f} mm3")
    carriage = box(*CARRIAGE[0], *CARRIAGE[1], *CARRIAGE[2])
    reach = union([cyl_y(6.0, clamp_front_y() - 80, clamp_front_y(), TENS_X0 + x, TENS_Z0 - CLAMP_DROP / 2)
                   for x in CLAMP_SCREW_X])
    toolhead = [e for n, e in lay["env"].items() if n not in ("X carriage", "X carriage plate")] + [carriage,
                                                                                                    lay["carrier"]]
    if "bracket" in lay:
        toolhead += [lay["bracket"]] + list(lay["daughter"].values()) + ffc_path(lay)[0]
    # One wiper arm per holder: upstream's puts the cartridge UP_X_C - X_C further along X than ours.
    wipers = {}
    for n, who, x_c, holder in (("wiper_arm", "our holder", X_C, hold_u),
                                ("wiper_arm_upstream_holder", "upstream's holder", UP_X_C, up_u)):
        print(f"  ..  {n}.stl, for {who}")
        snout, zone = snout_at_xmax(lay, x_c), wipe_zone(lay, x_c)
        arm, spg = wiper_arm(zone), sponge(zone)
        wipers[n] = (arm, spg)
        lo, hi = bounds(arm)
        ck(f"{n} is one solid", len(arm.decompose()) == 1,
           f"{(hi - lo).round(1)} mm, {arm.volume() / 1000:.1f} cm3 (~{arm.volume() / 1000 * PETG * 0.6:.0f} g printed)")
        hit = {k: overlap(arm, e) for k, e in genv.items()}
        worst = max(hit, key=hit.get)
        ck(f"{n} clear of the printer", hit[worst] < 0.5, f"worst: {worst} {hit[worst]:.1f} mm3")
        v = overlap(arm, clamp) + overlap(arm, cradle)
        ck(f"{n} meets the clamp face to face only", v < 0.5, f"{v:.2f} mm3")
        for s in (-SCREW_SLIDE, SCREW_SLIDE):
            moved = union([clamp, cradle, arm, case]).translate([s, 0, 0])
            v = overlap(moved, carriage) + sum(overlap(moved, e) for e in genv.values())
            ck(f"clamp slid {s:+.1f} mm on its screw slot: still clear", v < 0.5, f"{v:.2f} mm3")
        for s in (-ARM_SLOT, ARM_SLOT):
            a = arm.translate([0, 0, s])
            v = overlap(a, cradle) + overlap(a, clamp) + sum(overlap(a, e) for e in genv.values())
            ck(f"{n} {s:+.0f} mm on its slots: still clear", v < 0.5, f"{v:.2f} mm3")
        ck("hex key reaches both clamp screws with the arm on", overlap(reach, arm) < 0.5,
           f"{overlap(reach, arm):.1f} mm3 in the way")
        if holder is None:
            print(f"  ..  {who} not in .cache: toolhead sweep skipped (run with --fetch-upstream)")
        else:
            hold_p, cart_p = place(lay, holder), place(lay, cartridge_u(x_c))
            moving = union(toolhead + [hold_p, cart_p])
            fixed = union([clamp, cradle, case, arm])
            sweep = [(d, overlap(fixed, moving.translate([-d, 0, 0])))
                     for d in np.arange(X_WIPE - X_LIMIT, 150.1, 2.5)]
            d, v = max(sweep, key=lambda s: s[1])
            ck(f"toolhead with {who} clears the gantry-end parts from X {X_WIPE - 150:.0f} to the {X_LIMIT:.0f} stop",
               v < 0.5, f"worst {v:.1f} mm3 at X {X_WIPE - d:.1f}")
            for e in (-ARM_SLOT, ARM_SLOT):   # gantry off its modelled height; the arm's slots put the sponge back
                shifted = union([clamp, cradle, case]).translate([0, 0, e]) + arm
                v = max(overlap(shifted, moving.translate([-d, 0, 0])) for d, _ in sweep)
                ck(f"gantry {e:+.0f} mm off its modelled height, arm reset: toolhead still clear", v < 0.5,
                   f"{v:.1f} mm3")
            wipe = [(d, v) for d, v in sweep if d >= 0]
            brush = max(overlap(spg, hold_p.translate([-d, 0, 0])) for d, _ in wipe)
            ck(f"{who} clears the sponge on the way in to X {X_WIPE:.0f} (only the cartridge touches it)",
               brush < 0.5, f"{brush:.1f} mm3")
            past = max(overlap(spg, hold_p.translate([-d, 0, 0])) for d, _ in sweep if d < 0)
            if past > 0.5:
                print(f"  ..  past X {X_WIPE:.0f} the holder's underside drags on the sponge ({past:.0f} mm3): don't "
                      f"park the toolhead between {X_WIPE:.0f} and {X_LIMIT:.0f}")
        noz = place_point(lay, nozzle_u(x_c))
        a0, a1 = noz[0] - NOZZLE_ARRAY_L / 2, noz[0] + NOZZLE_ARRAY_L / 2
        (bx0, by0, _), (bx1, by1, _) = bounds(spg)
        squeeze = WIPE_TOP_Z - NOZZLE_PLATE_Z
        ck("sponge covers the nozzle columns at the wipe position, squeezed 0.3-1.5 mm",
           bx0 <= a0 and a1 <= bx1 and by0 + 3 <= noz[1] <= by1 - 3 and 0.3 <= squeeze <= 1.5,
           f"{squeeze:.2f} mm, {a0 - bx0:.1f} mm spare past the columns' left end")
        first, snout_first = X_WIPE - (a1 - bx0), X_WIPE - (snout[1] - bx0)
        ck("nozzles reach the sponge only beyond the print area", first > BED_X,
           f"from nozzle X {first:.1f} (print area ends at {BED_X:.0f}); the snout's far end brushes it from X "
           f"{snout_first:.1f}")
        print(f"  ..  sponge at X {bx0:+.1f}..{bx1:+.1f}, Y {by0:+.1f}..{by1:+.1f} from the hotend nozzle at X "
              f"{X_WIPE:.0f}")
    arm, spg = wipers["wiper_arm"]
    hold_p, cart_p = place(lay, hold_u), place(lay, cart_u)
    ck("cup rim at least 1 mm below the cartridge nozzle plate", NOZZLE_PLATE_Z - CUP_RIM_Z >= 1.0,
       f"{NOZZLE_PLATE_Z - CUP_RIM_Z:.2f} mm, so the arm can sit up to {NOZZLE_PLATE_Z - CUP_RIM_Z:.2f} mm too high "
       f"before the rim meets the snout")
    beyond = union([clamp, cradle]) ^ box(TENS_X0 + TENS_L + 0.01, 1000, -1000, 1000, -1000, 1000)
    gap = beyond.min_gap(genv["blue knob"], 20.0)
    ck("finger room around the tensioner knob (parts past the housing's end)", gap >= 4.0, f"{gap:.1f} mm")
    ox, oy, oz = case_offsets()
    j5 = np.array([CASE_J5[0] + ox, oy - CASE_T, CASE_J5[1] + oz])
    db = board_point(sum(DB_HEADER[2:]) / 2, sum(DB_HEADER[:2]) / 2, IDC_H)   # top of the ribbon socket
    far, near = np.linalg.norm(j5 - db + [X_WIPE - STEPPER_X[0], 0, 0]), np.linalg.norm(j5 - db)
    print(f"  ..  wipe: nozzle to X {X_WIPE:.0f}, then strokes to X ~{X_WIPE - 20:.0f} and back; never past "
          f"{X_LIMIT:.0f}")
    print(f"  ..  ribbon J5 (assumed under the lid's 9 x 24 mm slot) to the daughter board: {far:.0f} mm straight at "
          f"X min, {near:.0f} mm at the wipe position")
    ck(f"{RIBBON_L:.0f} mm ribbon reaches the toolhead at X min", RIBBON_L > far, f"{RIBBON_L - far:+.0f} mm spare")
    if RIBBON_HAVE < far + 50.0:
        print(f"  ..  Brett's {RIBBON_HAVE:.0f} mm ribbon is {'too short' if RIBBON_HAVE < far else 'tight'} here; "
              f"use {RIBBON_L:.0f} mm")
    if RIBBON_L < far + 50.0:
        print(f"  WARN the {RIBBON_L:.0f} mm ribbon leaves {RIBBON_L - far:.0f} mm for the bends at X min; "
              f"use {np.ceil((far + 50.0) / 50.0) * 50:.0f} mm or longer")

    outputs = {
        lay["stl"]: to_bed(rot(lay["carrier"], rx=180)),        # upside down, deck on the bed
        "polydye_holder.stl": to_bed(hold_u),
        "pogo_shims.stl": to_bed(pogo_shims()),
        "height_gauges.stl": to_bed(height_gauges()),
        "fit_holder_interface.stl": to_bed(rot(coupon_interface(), rx=90)),
        "fit_holder_ring.stl": to_bed(coupon_holder_ring()),
        "fit_motor_side.stl": to_bed(rot(coupon_motor_side(lay["carrier"]), ry=90)),
        "gantry_clamp.stl": to_bed(rot(clamp, ry=90)),          # standing on its right end
        "mb_cradle.stl": to_bed(rot(cradle, rx=-90)),           # lying on its back
        "wiper_arm.stl": to_bed(arm),                           # standing on its foot
        "wiper_arm_upstream_holder.stl": to_bed(wipers["wiper_arm_upstream_holder"][0]),
        "fit_gantry_clamp.stl": to_bed(rot(coupon_gantry_clamp(clamp), ry=90)),
        "daughter_bracket.stl": to_bed(lay["bracket"]),                              # flat, tray down
    }
    print("Fit coupons")
    for n, m in outputs.items():
        if n.startswith("fit_"):
            ck(f"{n[:-4]} is one solid", len(m.decompose()) == 1, f"{m.volume() / 1000:.1f} cm3")
    if ck.failed:
        print(f"{ck.failed} check(s) FAILED")
    if TO_TEST - outputs.keys():
        raise SystemExit(f"TO_TEST names parts that aren't built: {sorted(TO_TEST - outputs.keys())}")
    print("Writing STLs (print orientation)")
    for n, m in outputs.items():
        print(f"  {os.path.relpath(write_stl(m, n), HERE)}  {m.volume() / 1000:5.1f} cm3")

    if not args.no_render:
        print("Rendering")
        grey, white, yellow = (0.62, 0.62, 0.66), (0.93, 0.93, 0.9), (0.95, 0.85, 0.3)
        orange, blue, dark, green = (0.95, 0.55, 0.15), (0.25, 0.5, 0.9), (0.2, 0.2, 0.22), (0.1, 0.6, 0.25)
        colours = {"Zero-Y bracket": yellow, "BLTouch": white, "BLTouch ears": white, "hotend cables": (0.85, 0.35, 0.3),
                   "heatsink fins": (0.85, 0.85, 0.9), "blower duct cover": (0.8, 0.8, 0.82)}
        hidden = ("stock probe bracket", "cables front-left", "X carriage", "X carriage plate")
        views = [("front-right", 22, -55), ("front", 0, -90), ("top", 90, -90)]
        img = os.path.join(HERE, "images")
        env, dbp = lay["env"], lay["daughter"]
        ref = [(m, colours.get(n, grey), 0.18) for n, m in env.items() if n not in hidden]
        extra = [(lay["bracket"], orange, 1.0), (dbp["daughter board"], green, 1.0)]
        extra += [(m, dark, 0.8) for n, m in dbp.items() if n != "daughter board"]
        extra += [(m, yellow, 0.9) for m in ffc_path(lay)[0]]
        render(ref + extra + [(lay["carrier"], orange, 1.0), (place(lay, hold_u), blue, 1.0),
                              (place(lay, cart_u), dark, 0.9)],
               os.path.join(img, f"assembly_{lay['key']}.png"), views,
               f"{lay['title']}: carrier (orange), our holder (blue), cartridge (dark), daughter board (green) on its "
               f"tray over the motor, FFC (yellow) on the Sprite (grey: nominal envelope)")
        crop = box(-25, 60, -65, 25, 35, 115)
        near = [(env[n] ^ crop, colours.get(n, grey), 0.45) for n in
                ("motor (front part)", "Sprite body", "filament inlet", "filament (straight up)", "filament lever",
                 "BLTouch", "Zero-Y bracket")]
        near += [(m ^ crop, c, a) for m, c, a in ((lay["carrier"], orange, 0.5), (place(lay, hold_u), blue, 0.6),
                                                  (place(lay, cart_u), dark, 0.4), (place(lay, board), green, 0.6))]
        near += [(lay["bracket"], orange, 1.0), (dbp["daughter board"], green, 1.0)]
        near += [(m, dark, 0.6) for n, m in dbp.items() if n != "daughter board"]
        near += [(screw_heads(), dark, 1.0)] + [(m, yellow, 1.0) for m in ffc_path(lay)[0]]
        render(near, os.path.join(img, "daughter_board_mount.png"),
               [("front-right", 25, -55), ("front", 0, -90), ("top", 90, -90)],
               f"Daughter board (green) flat on its tray (orange) over the Sprite's motor, turned {DB_ROT:.0f} "
               f"degrees so J1 faces the holder; the kit FFC (yellow) arches from the interface board into J1")
        render([(hold_u, blue, 1.0), (cart_u, dark, 0.3), (board, green, 1.0)],
               os.path.join(img, "holder.png"), [("front-left", 25, -125), ("back-right", 25, 55), ("top", 90, -90)],
               "Our holder (frame U) with the cartridge model (dark) and the interface board (green)")
        sh = [-60.0, 0, 0]   # toolhead drawn 60 mm left of the wipe position so the wiper shows
        ref = [(m.translate(sh), grey, 0.18) for n, m in env.items() if n not in hidden]
        ref += [(m, grey, 0.3) for n, m in genv.items() if n not in ("X beam and rail", "right Z upright")]
        db_ref = [(lay["bracket"].translate(sh), orange, 1.0), (dbp["daughter board"].translate(sh), green, 1.0)]
        render(ref + db_ref + [(box(*CARRIAGE[0], *CARRIAGE[1], *CARRIAGE[2]).translate(sh), grey, 0.15),
                      (lay["carrier"].translate(sh), orange, 1.0), (hold_p.translate(sh), blue, 1.0),
                      (cart_p.translate(sh), dark, 0.9), (clamp, orange, 1.0), (cradle, (0.95, 0.7, 0.2), 1.0),
                      (case, white, 0.6), (arm, orange, 1.0), (spg, yellow, 1.0)],
               os.path.join(img, "assembly_gantry_end.png"), [("front-right", 18, -60), ("front", 0, -90), ("top", 90, -90)],
               "Right gantry end: clamp, cradle and wiper arm (orange), upstream's case (white), sponge (yellow); "
               "toolhead 60 mm left of X 245 (at X 245 the snout sits on the sponge)")
        if up_u is not None:
            render([(up_u, grey, 1.0), (cartridge_u(UP_X_C), dark, 0.3),
                    (hold_u.translate([70, 0, 0]), blue, 1.0), (cart_u.translate([70, 0, 0]), dark, 0.3)],
                   os.path.join(HERE, ".cache", "holder_compare.png"), [("front-left", 25, -125), ("top", 90, -90)],
                   "Upstream holder (grey, left) vs ours (blue, right), same frame and cartridge model")
    return 1 if ck.failed else 0


if __name__ == "__main__":
    sys.exit(main())
