#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Barracks level 3 (barracks2b0), modelled by hand from its HD sprite.

`at(x, y, height)` takes a pixel of the 512 px HD sprite enlarged to 1536 px, and a
height in map tiles, so a part moves by pointing at a new place in the art. The back
is invented: the sprite does not show it. README.md beside this file has the steps.

The rock tower is barracks level 1's (barracks0b0.py), in grey, in a pit: its roof is about level
with the rim. Round it stand an armoured rim, a scorpion tail, a watchtower clinging to the pit's
wall and two machines on the rim, whose claws reach over the roof. The grass is y = 0.

    python content-src/gfx/authored/buildings/barracks2b0.py    # rewrites barracks2b0.glb
"""
import numpy as np

from barracks0b0 import HERE, ROOF, UP, Model, ring_faces, stack, tower, unit
from barracks0b0 import at as view
from building_mesh import spline

model = Model("barracks_level_3", {
    "earth": ((142, 119, 91), 0.95),
    "earth_low": ((104, 86, 66), 1.0),
    "earth_dark": ((62, 50, 38), 1.0),
    "earth_ink": ((104, 84, 62), 0.95),
    "pit": ((26, 23, 21), 1.0),
    "metal": ((94, 94, 97), 0.55),
    "metal_light": ((132, 132, 136), 0.5),
    "metal_dark": ((62, 62, 65), 0.6),
    "white": ((222, 222, 224), 0.4),
    # the tower's own names
    "sand": ((134, 124, 112), 0.95),
    "rock": ((112, 102, 92), 0.9),
    "rock_light": ((124, 113, 102), 0.9),
    "rock_dark": ((100, 90, 81), 0.9),
    "crevice": ((44, 37, 32), 1.0),
    "roof": ((114, 97, 86), 0.85),
    "roof_side": ((104, 91, 80), 0.85),
    "roof_ink": ((76, 63, 55), 0.9),
    "team": ((60, 205, 85), 0.35),
})
PIT = 1.42       # depth of the pit
RIM = 0.36       # the armoured rim
TOWER_TOP = 0.44  # the rock tower's roof
LIFT = 194.3     # sprite rows that one tile of height covers


sunk = 0.0  # tiles that whatever is being built stands lower than its heights say, at the same sprite pixels


def at(x, y, height=0.0):
    return view(x, y, height - sunk)


at.sin, at.cos = view.sin, view.cos


def curve(points, steps=8):
    return spline([at(*p) for p in points], steps, closed=False)


def bar(name, material, points, radius, sides=10, flatten=None, steps=8, smooth=True):
    """A tube through (column, row, height) points, its radius given at each of them."""
    path = curve(points, steps)
    where = np.linspace(0, 1, len(path))
    model.tube(name, material, path, np.interp(where, np.linspace(0, 1, len(radius)), radius), sides, flatten, smooth=smooth)


def standing(row, points):
    """(column, row, height) for sprite pixels of something upright over one ground row."""
    return [(x, y, (row - y) / LIFT) for x, y in points]


def onto(names, points, lift=0.0):
    """Where sprite pixels fall on parts already made, `lift` nearer the viewer."""
    triangles = np.concatenate([t for (name, _), pieces in model.parts.items() if name in names for t, _ in pieces])
    a, u, v = triangles[:, 0], triangles[:, 1] - triangles[:, 0], triangles[:, 2] - triangles[:, 0]
    sight = np.array([0, at.sin, at.cos])
    p = np.cross(sight, v)
    det = (u * p).sum(1)
    det = np.where(np.abs(det) < 1e-9, np.inf, det)
    starts, found = np.array([at(x, y) for x, y in points]), []
    for start in starts:
        to = start - a
        q = np.cross(to, u)
        s, t = (to * p).sum(1) / det, q @ sight / det
        hit = (s >= 0) & (t >= 0) & (s + t <= 1) & np.isfinite(det)
        found.append(((v * q).sum(1) / det)[hit].max() if hit.any() else np.nan)
    found = np.where(np.isnan(found), np.nanmean(found), found)  # just off the edge: about as near as the rest
    return starts + (found + lift)[:, None] * sight


def trace(name, material, on, points, width, lift=0.0, sides=6):
    """A line drawn along sprite pixels on parts already made."""
    dense = [tuple(p) for a, b in zip(np.array(points[:-1], float), np.array(points[1:], float)) for p in np.linspace(a,
        b, 5)[:-1]]
    path = onto(on, [*dense, points[-1]], lift)
    width = np.interp(np.linspace(0, 1, len(path)), np.linspace(0, 1, len(np.atleast_1d(width))), np.atleast_1d(width))
    model.tube(name, material, path, width, sides)


# --- pit -----------------------------------------------------------------------------
FLOOR_EDGE = [
    (62, 1000), (70, 900), (108, 815), (170, 728), (250, 655), (350, 592), (460, 530), (600, 498), (800, 478), (960, 485),
    (1120, 525), (1250, 605), (1350, 695), (1425, 795), (1462, 900), (1462, 1040), (1435, 1140), (1370, 1225), (1285, 1300),
    (1180, 1365), (1080, 1422), (1010, 1450), (930, 1474), (830, 1488), (740, 1486), (680, 1490), (600, 1480), (530, 1460),
    (440, 1424), (330, 1352), (220, 1285), (135, 1200), (80, 1105)]
edge = spline([at(x, y) for x, y in FLOOR_EDGE], 3)
model.pit("pit", edge, PIT, 0.70, [("earth", 0.55), ("earth_low", 0.80), ("earth_dark", 1.0)], "pit")
for line in ([(540, 520), (562, 680)], [(205, 760), (235, 840)], [(120, 900), (150, 1040)], [(180, 900), (215, 1060)],
             [(1212, 705), (1200, 860)],
             [(1225, 790), (1222, 850)], [(1130, 640), (1118, 680)], [(490, 740), (488, 650), (515, 642), (545, 690)],
             [(250, 940), (235, 960), (262, 1030)],
             [(400, 1010), (430, 1060), (425, 1110)], [(650, 505), (655, 580), (620, 640)], [(1335, 850), (1340, 890)],
             [(700, 560), (760, 575), (800, 540)]):
    trace("pit_crack", "earth_ink", ["pit", "pit_floor"], line, 0.012)

# --- the rock tower ------------------------------------------------------------------------------
shift = at(37, 405, TOWER_TOP) - at(0, 0, ROOF)
tower(model, shift, -PIT - shift[1])

# --- armoured rim, open at the front -----------------------------------------------------------------


def wall(name, material, points, profile, steps=8):
    """An open wall along rim-top pixels; `profile` lists (distance outward, height)."""
    path = curve([(x, y, RIM) for x, y in points], steps) * [1, 0, 1]
    along = unit(np.gradient(path, axis=0))
    outward = np.cross(along, UP)
    if ((path - at(765, 1000)) * outward).sum() < 0:
        outward = -outward
    rings = np.stack([path + outward * d + UP * h for d, h in profile], 1)
    n, last = len(profile), (len(path) - 1) * len(profile)
    caps = [f for i in range(1, n - 1) for f in ((0, i, i + 1), (last, last + i + 1, last + i))]
    model.solid(name, material, rings.reshape(-1, 3), ring_faces(len(path), n) + caps)


BACK_LEFT = [(165, 775), (222, 702), (284, 638), (352, 586), (455, 525), (560, 500), (660, 472), (780, 462), (900, 470)]
BACK_RIGHT = [(1060, 505), (1130, 540), (1200, 585), (1275, 632), (1345, 705), (1400, 790), (1437, 870), (1446, 960),
              (1436, 1050), (1412, 1130)]
for points in (BACK_LEFT, BACK_RIGHT):
    wall("rim", "metal_dark", points, [(0.10, 0), (0.095, 0.26), (0.05, 0.33), (-0.06, 0.33), (-0.09, 0.26), (-0.09, 0)])
    for first in range(len(points) - 1):  # overlapping plates on top
        a, b = np.array(points[first], float), np.array(points[first + 1], float)
        piece = [tuple(a + (b - a) * t) for t in (0.06, 0.5, 0.94)]
        grow = 0.015 * (first % 2)
        wall("rim_plate", "metal" if first % 2 else "metal_light", piece,
             [(0.105 + grow, 0.16), (0.10 + grow, 0.30), (0.05, 0.37 + grow), (-0.045, 0.37 + grow), (-0.075, 0.30),
              (-0.075, 0.2)], 4)


def inlay(outline, height, material="white", thick=0.05):
    """A flat plate with a bevelled edge, traced at its top."""
    middle = np.mean(outline, 0)
    small = [middle + (np.array(p) - middle) * 0.86 for p in outline]
    low, high = (np.array([at(x, y, height) for x, y in o]) for o in (outline, small))
    stack(model, "inlay", material, [low - UP * thick, low - UP * 0.015, high], outline)


inlay([(565, 500), (570, 480), (632, 446), (655, 445), (668, 460), (664, 474), (600, 515), (575, 518)], 0.42)
inlay([(684, 443), (770, 441), (790, 457), (770, 474), (684, 474)], 0.42)
inlay([(772, 484), (792, 462), (814, 490), (814, 516), (800, 496)], 0.42)
inlay([(262, 614), (300, 574), (342, 564), (330, 584), (268, 624)], 0.42, "metal_light")
bar("fin", "metal", [(192, 735, 0.35), (165, 820, 0.36), (130, 880, 0.24)], [0.05, 0.10, 0.02], 8)
bar("fin_edge", "white", [(192, 722, 0.42), (150, 765, 0.46), (115, 825, 0.40)], [0.035, 0.065, 0.045], 8)
model.ellipsoid("rim_bulge", "metal_light", at(1432, 812, 0.34), (0.095, 0.13, 0.17), 7, smooth=False)
model.ellipsoid("rim_bulge", "metal", at(1448, 870, 0.30), (0.09, 0.12, 0.15), 7, smooth=False)
bar("rim_horn", "white", [(1352, 800, 0.35), (1358, 745, 0.52), (1330, 760, 0.58), (1285, 815, 0.44)],
    [0.04, 0.085, 0.07, 0.004], 9)
inlay([(1348, 1162), (1372, 1140), (1410, 1124), (1434, 1122), (1438, 1145), (1415, 1188), (1398, 1186), (1392, 1158)],
      0.44, thick=0.09)

# --- scorpion tail ------------------------------------------------------------------------------------
sunk = 0.5   # it grips the rim and hangs a little into the pit
TAIL = 604   # row under the trunk's middle
FACE = 672   # and under its front
GRIP = [(868, 588), (955, 640), (1035, 688), (1076, 660), (1105, 598), (1070, 520), (985, 480), (900, 490), (862, 530)]
low = np.array([at(x, y, 0.2) for x, y in GRIP]) - UP * 0.02
hub = at(972, TAIL)
waist = hub + (low * [1, 0, 1] - hub) * [0.80, 0, 0.62] + UP * 0.62
neck = hub + (low * [1, 0, 1] - hub) * [0.72, 0, 0.46] + UP * 0.92
model.loft("tail_base", "metal_dark", low, waist)
model.loft("tail_base", "metal", waist, neck)
bar("tail_trunk", "metal", standing(TAIL, [(978, 470), (975, 400), (970, 300), (963, 200), (952, 120), (944, 75)]),
    [0.26, 0.245, 0.225, 0.215, 0.18, 0.12], 10, smooth=False)
bar("tail_curl", "metal", standing(TAIL, [(950, 95), (890, 76), (825, 95), (783, 145), (775, 200), (800, 234), (850, 248),
                                          (895, 247)]),
    [0.135, 0.13, 0.125, 0.115, 0.11, 0.075, 0.035, 0.003], 10)
trace("tail_curl_edge", "metal_light", ["tail_curl"], [(890, 52), (840, 66), (800, 96)], [0.02, 0.04, 0.012])
for x, y, tall in ((778, 86, 0.07), (762, 118, 0.07), (905, 48, 0.06), (972, 70, 0.06), (1004, 125, 0.08),
                   (1012, 152, 0.07)):  # scales on the outer edge
    model.boulder("tail_scale", "metal_dark", at(x, y, (TAIL - y) / LIFT - 0.05), (0.045, tall, 0.06), seed=int(x))
bar("stinger", "white", standing(TAIL, [(880, 128), (858, 150), (844, 186)]), [0.03, 0.035, 0.004], 8)
bar("tail_branch", "metal", standing(TAIL + 20, [(1010, 285), (1050, 250), (1108, 206)]), [0.08, 0.06, 0.035], 8,
    smooth=False)
model.ellipsoid("tail_branch", "metal_light", at(1108, 207, (TAIL + 20 - 207) / LIFT), 0.036, 6)
for outline in ([(872, 197), (890, 193), (894, 238), (880, 236)], [(880, 258), (895, 256), (897, 298), (878, 296)],
                [(862, 365), (878, 336), (898, 342), (886, 375), (884, 406), (864, 408), (856, 390)],
                [(1064, 372), (1088, 378), (1096, 410), (1078, 444), (1068, 425)],
                [(1082, 466), (1100, 450), (1130, 470), (1142, 492), (1128, 510)]):
    face = np.array([at(x, y, (TAIL + 12 - y) / LIFT) for x, y in outline])
    stack(model, "tail_plate", "white", [face - [0, 0, 0.09], face,
                                         face * [0.98, 1, 1] + [0.02 * face[:, 0].mean(), 0, 0.02]], outline)


TRUNK = ["tail_trunk", "tail_curl", "tail_branch"]
for points, width, material in (([(966, 82), (985, 150), (1005, 240)], 0.024, "metal_dark"),
                                ([(1005, 240), (1018, 258), (1055, 226)], 0.016, "metal_dark"),
                                ([(925, 150), (936, 230), (955, 330)], 0.022, "metal_dark"),
                                ([(928, 150), (962, 220), (984, 325)], 0.022, "metal_dark"),
                                ([(938, 200), (955, 250), (968, 325)], 0.034, "metal_light"),
                                ([(918, 98), (908, 125), (880, 118)], 0.012, "metal_dark"),
                                ([(1030, 300), (1040, 400)], 0.014, "metal_dark")):
    trace("tail_groove", material, TRUNK, points, width)
model.ellipsoid("orb", "team", at(962, 397, (FACE + 34 - 397) / LIFT), 0.154, 20)
turn = np.linspace(0, 2 * np.pi, 32, endpoint=False)
orb = at(962, 397, (FACE + 34 - 397) / LIFT)
model.tube("orb_seat", "metal_dark", orb + np.stack([0.155 * np.cos(turn), 0.155 * np.sin(turn), 0 * turn - 0.05], 1),
           0.035, 6, closed=True)
sunk = 0.0
# Roots running from the trunk into the rim, and the ribbed vents at its foot.
bar("tail_root", "metal", [(1010, 420, 0.45), (1070, 500, 0.34), (1135, 558, 0.36), (1215, 610, 0.28)],
    [0.14, 0.12, 0.115, 0.10], 8, smooth=False)
bar("tail_root", "metal_dark", [(1035, 480, 0.30), (1085, 560, 0.10), (1150, 612, 0.02), (1205, 640, 0.02)],
    [0.10, 0.10, 0.08, 0.04], 8, smooth=False)
bar("tail_root", "metal", [(920, 415, 0.45), (872, 448, 0.36), (825, 465, 0.34), (775, 474, 0.30)],
    [0.12, 0.10, 0.09, 0.08], 8, smooth=False)
bar("tail_root", "metal_dark", [(900, 470, 0.22), (870, 510, 0.10), (815, 505, 0.14)], [0.08, 0.07, 0.03], 7, smooth=False)
for top, foot, wide, material in (((935, 480), (902, 585), 0.035, "metal_light"), ((966, 480), (942, 620), 0.04, "metal"),
                                  ((1015, 545), (985, 632), 0.055, "metal_light"),
                                  ((1045, 550), (1020, 655), 0.05, "metal_light"),
                                  ((1078, 565), (1050, 665), 0.04, "metal")):
    down = at(*foot, 0.2 - 0.5) + [0, 0, 0.02]
    model.tube("tail_vent", material, [down, at(top[0], top[1], 0.28) * [1, 1, 0] + [0, 0, hub[2] + 0.17]],
               [wide * 1.2, wide * 0.7], 4, smooth=False)

# --- watchtower on three legs ---------------------------------------------------------------------------
sunk = 1.1   # its shoulders are level with the rim, its feet on the pit's wall
WATCH = 865  # row under its middle
post = at(405, WATCH)


def quad(height, left, front, right, scale=1.0, dx=0.0):
    """A square seen by its corner: the near corner is `front`, all in sprite columns."""
    x = [(c - 405) / 384 * scale + dx for c in (left, front, right, left + right - front)]
    z = [0.02, 0.17, -0.05, -0.20]
    return np.array([post + [a, height, b * scale] for a, b in zip(x, z)])


def panel(low, high, u, v, out=0.0):
    """A point on the near right face of the block between two quads."""
    a, b = (q[1] + (q[2] - q[1]) * u for q in (low, high))
    normal = unit(np.cross(low[2] - low[1], high[1] - low[1]))
    return a + (b - a) * v + normal * (out if normal[2] > 0 else -out)


keel, belly, shoulder = quad(0.70, 345, 380, 440, 0.8), quad(0.86, 340, 388, 464), quad(1.46, 346, 388, 468)
model.loft("watch_box", "metal_dark", keel, belly)
model.loft("watch_box", "metal", belly, shoulder)
collar, brow, crown = quad(1.52, 340, 385, 455, 0.95), quad(1.88, 312, 350, 448), quad(1.95, 306, 342, 452, 1.05)
model.loft("watch_neck", "metal_dark", shoulder, collar)
model.loft("watch_head", "metal", collar, brow)
model.loft("watch_head", "metal_light", brow, crown)
for corner, tip in ((0, (298, 457)), (3, (378, 414)), (2, (454, 400)), (1, (330, 520))):
    base = crown[corner] + (crown.mean(0) - crown[corner]) * 0.18 - UP * 0.04
    if corner == 1:
        continue
    end = at(*tip, (WATCH - 40 - tip[1]) / LIFT)
    model.tube("watch_spike", "metal", [base, (base + end) / 2 + UP * 0.02, end], [0.075, 0.045, 0.002], 5, smooth=False)
frame = [panel(belly, shoulder, u, v, 0.006) for u, v in ((0.1, 0.1), (0.9, 0.1), (0.9, 0.9), (0.1, 0.9))]
model.tube("watch_frame", "metal_light", frame, 0.012, 5, closed=True, smooth=False)
for glyph in ([(0.15, 0.85), (0.35, 0.45), (0.45, 0.25)], [(0.5, 0.9), (0.52, 0.55), (0.45, 0.25)],
              [(0.85, 0.75), (0.65, 0.5), (0.8, 0.3)],
              [(0.45, 0.25), (0.6, 0.35), (0.8, 0.3)], [(0.3, 0.75), (0.42, 0.62)]):
    model.tube("watch_glyph", "metal_dark", [panel(collar, brow, u, v, 0.004) for u, v in glyph], 0.013, 5)
bar("watch_tusk", "white", standing(WATCH + 25, [(358, 650), (300, 692), (244, 732)]), [0.04, 0.052, 0.046], 10)
bar("watch_leg", "metal", [(362, 725, 0.78), (325, 785, 0.55), (292, 852, 0.27)], [0.06, 0.045, 0.045], 6, smooth=False)
bar("watch_leg", "metal", [(385, 735, 0.72), (390, 780, 0.48), (402, 850, 0.20)], [0.055, 0.045, 0.03], 6, smooth=False)
bar("watch_leg", "metal", [(415, 700, 0.78), (445, 730, 0.5), (490, 772, 0.20)], [0.055, 0.045, 0.03], 6, smooth=False)
bar("watch_claw", "metal", [(300, 855, 0.29), (258, 850, 0.30), (228, 898, 0.21)], [0.05, 0.04, 0.008], 6, smooth=False)
bar("watch_claw", "metal", [(298, 850, 0.29), (300, 872, 0.25), (280, 908, 0.21)], [0.05, 0.045, 0.008], 6, smooth=False)

sunk = 0.0


def lying(rows, traced, heights):
    """Lowers (column, row, height) points traced as if a machine stood upright, by what brings its
    middle line from the heights `traced` to `heights` at each sprite row; the pixels stay."""
    return lambda points: [(x, y, h + np.interp(y, rows, np.subtract(heights, traced))) for x, y, h in points]


# --- left machine: a tusked hull rising to a claw over the roof -----------------------------------------------
left = lying([880, 930, 995, 1085, 1180, 1290, 1375, 1445], [2.25, 2.08, 1.81, 1.46, 1.01, 0.58, 0.30, 0.08],
             [0.72, 0.68, 0.64, 0.58, 0.50, 0.38, 0.26, 0.08])
bar("hull", "metal", left([(395, 1445, 0.08), (320, 1375, 0.30), (262, 1290, 0.58), (258, 1180, 1.01), (300, 1085, 1.46),
                      (365, 995, 1.81), (420, 930, 2.08)]),
    [0.08, 0.20, 0.25, 0.25, 0.19, 0.13, 0.05], 14)
bar("hull", "metal", left([(105, 1110, 0.30), (165, 1165, 0.44), (240, 1200, 0.67)]), [0.14, 0.24, 0.25], 14)
bar("hull", "metal_dark", left([(208, 1265, 0.22), (262, 1322, 0.20), (340, 1380, 0.15), (440, 1450, 0.10)]),
    [0.18, 0.19, 0.16, 0.06], 12, smooth=False)
bar("hull_crest", "white", left([(290, 1070, 1.55), (300, 1005, 1.84), (350, 955, 2.00), (425, 920, 2.16)]),
    [0.035, 0.085, 0.075, 0.035], 9)
bar("hull_claw", "metal_dark", left([(415, 915, 2.10), (465, 885, 2.23), (535, 880, 2.25)]), [0.05, 0.075, 0.068], 9)
bar("hull_claw", "white", left([(533, 880, 2.25), (580, 885, 2.24), (634, 906, 2.16)]), [0.066, 0.045, 0.002], 9)
bar("hull_tusk", "white", left([(100, 1095, 0.44), (78, 1055, 0.56), (76, 1012, 0.63)]), [0.12, 0.085, 0.015], 9)
bar("hull_tusk", "white", left([(85, 1225, 0.46), (125, 1185, 0.70), (190, 1138, 0.98)]), [0.045, 0.072, 0.004], 9)
HULL = ["hull"]
trace("hull_ridge", "metal_light", HULL, [(318, 1285), (300, 1190), (318, 1100), (372, 1010)], [0.015, 0.05, 0.045, 0.01])
for y in (1308, 1345, 1385):  # bands round the lower hull
    x = 215 + (y - 1308) * 0.9
    trace("hull_band", "metal_light", HULL, [(x - 28, y + 10), (x + 5, y - 4), (x + 38, y - 20)], [0.014, 0.03, 0.014])
trace("hull_emblem", "white", HULL, [(236, 1186), (258, 1172), (268, 1196), (250, 1232), (212, 1264)],
      [0.014, 0.03, 0.036, 0.034, 0.014], 0.01, 8)
model.ellipsoid("hull_emblem", "white", onto(HULL, [(214, 1204)])[0], (0.052, 0.045, 0.085), 6, smooth=False)
trace("hull_strap", "white", HULL, [(322, 1258), (332, 1292), (342, 1328)], 0.042, 0.02, 4)
for a, b in (((312, 1355), (362, 1328)), ((335, 1388), (382, 1348)), ((365, 1415), (405, 1382))):
    trace("hull_strap", "white", HULL, [a, b], [0.03, 0.04], 0.02)

# --- right machine: a beetle with spines, claws over the roof and legs outside the arena --------------------------
right = lying([890, 965, 1065, 1165, 1265, 1345], [2.10, 1.89, 1.48, 1.03, 0.56, 0.20], [0.70, 0.66, 0.60, 0.50, 0.38, 0.20])
bar("beetle", "metal", right([(1100, 890, 2.10), (1155, 965, 1.89), (1215, 1065, 1.48), (1270, 1165, 1.03), (1268, 1265, 0.56),
                        (1235, 1345, 0.20)]),
    [0.10, 0.155, 0.19, 0.225, 0.22, 0.10], 14)
bar("beetle_shell", "metal_dark", right([(1240, 965, 1.68), (1290, 1070, 1.27), (1320, 1190, 0.82), (1300, 1280, 0.39)]),
    [0.05, 0.10, 0.15, 0.08], 12)
bar("beetle_shell", "metal", [(1405, 1165, 0.30), (1370, 1230, 0.27), (1310, 1300, 0.20)], [0.09, 0.14, 0.09], 10,
    smooth=False)
model.ellipsoid("beetle_head", "metal_light", at(*right([(1112, 902, 2.16)])[0]), (0.115, 0.08, 0.10), 10)
bar("beetle_claw", "metal_dark", right([(1085, 890, 2.14), (1020, 883, 2.20), (945, 893, 2.16)]), [0.075, 0.05, 0.002], 9)
bar("beetle_claw", "metal_dark", right([(1095, 935, 2.05), (1060, 970, 2.08), (998, 978, 2.10)]), [0.065, 0.045, 0.002], 9)
for base, bend, tip, h in (((1192, 975), (1222, 935), (1226, 858), 1.93), ((1242, 1042), (1278, 1015), (1302, 946), 1.58),
                           ((1275, 1128), (1318, 1100), (1360, 1048), 1.27)):
    h = right([(*base, h)])[0][2]
    model.ellipsoid("beetle_socket", "white", at(*base, h), (0.055, 0.055, 0.06), 8)
    bar("beetle_spine", "white", [(*base, h), (*bend, h + 0.10), (*tip, h + 0.24)], [0.05, 0.045, 0.002], 9)
BEETLE = ["beetle"]
eye = onto(BEETLE, [(1170, 1035)])[0]
gaze = unit(np.array([-0.35, 0.65, 0.65]))
east = unit(np.cross(UP, gaze))
loop = np.cos(turn)[:, None] * east + np.sin(turn)[:, None] * np.cross(gaze, east)
model.tube("beetle_eye", "metal_dark", eye + loop * 0.06, 0.016, 6, closed=True)
model.ellipsoid("beetle_eye", "metal_light", eye, 0.042, 8)
BOX = [(1150, 1135), (1212, 1118), (1236, 1165), (1246, 1235), (1222, 1262), (1188, 1278), (1154, 1235), (1146, 1180)]
near = np.array([0, at.sin, at.cos])
box = onto(BEETLE, [(max(x, 1200), y) for x, y in BOX]) * [0, 1, 1] + [[(x / 1536 - 0.5) * 4, 0, 0] for x, _ in BOX]
stack(model, "beetle_box", "metal_light", [box - near * 0.16, box + near * 0.05,
                                           box.mean(0) + (box - box.mean(0)) * 0.9 + near * 0.08], BOX)
for y in (1167, 1207):
    slot = onto(["beetle_box"], [(1172, y - 8), (1206, y - 20), (1212, y - 2), (1176, y + 12)])
    model.loft("beetle_vent", "metal_dark", slot - near * 0.03, slot + near * 0.012)
for spot in onto(["beetle", "beetle_shell"], [(1298, 1182), (1310, 1225), (1318, 1255)]):
    model.ellipsoid("beetle_rivet", "metal_light", spot, 0.024, 5)
bar("beetle_leg", "white", [(1205, 1335, 0.34), (1130, 1385, 0.22), (1058, 1420, 0.12)], [0.09, 0.09, 0.068], 8,
    smooth=False)
bar("beetle_leg", "metal_dark", [(1060, 1420, 0.12), (1010, 1445, 0.08), (950, 1465, 0.03)], [0.066, 0.04, 0.004], 8,
    smooth=False)
bar("beetle_leg", "metal", [(1235, 1320, 0.32), (1290, 1365, 0.20), (1335, 1402, 0.07)], [0.08, 0.065, 0.045], 7,
    smooth=False)
bar("beetle_leg", "metal", [(1330, 1400, 0.08), (1378, 1374, 0.06), (1436, 1400, 0.03)], [0.045, 0.04, 0.012], 6,
    smooth=False)
bar("beetle_leg", "metal", [(1330, 1400, 0.08), (1296, 1435, 0.05), (1362, 1472, 0.03)], [0.045, 0.045, 0.02], 6,
    smooth=False)
bar("beetle_leg", "metal_dark", [(1390, 1230, 0.12), (1415, 1210, 0.14), (1462, 1236, 0.04)], [0.05, 0.035, 0.01], 6,
    smooth=False)
bar("beetle_leg", "metal_light", [(1110, 1425, 0.10), (1130, 1440, 0.05), (1148, 1455, 0.03)], [0.04, 0.04, 0.03], 6,
    smooth=False)

model.save(HERE / "barracks2b0.glb")
