#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Swimming pool level 2 (pool1b0), modelled by hand from its HD sprite.

`at(x, y, height)` takes a pixel of the 768 px HD sprite enlarged to 1536 px, and a
height in map tiles, so a part moves by pointing at a new place in the art. The back
is invented: the sprite does not show it. README.md beside this file has the steps.

    python content-src/gfx/authored/buildings/pool1b0.py    # rewrites pool1b0.glb
"""
import sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[3] / "tools/artwork"))
from building_mesh import Model, SpriteView, ring_faces, spline, unit  # noqa: E402

at = SpriteView(1536, tiles=6)
PIXEL = 6 / 1536  # tiles
model = Model("pool_level_2", {
    "ivory": ((214, 192, 167), 0.6),
    "tan": ((186, 150, 122), 0.7),
    "rust": ((150, 74, 46), 0.8),
    "grey": ((132, 132, 134), 0.7),
    "grey_dark": ((74, 72, 74), 0.9),
    "water": ((24, 52, 148), 0.15),
    "water_light": ((30, 62, 154), 0.15),
    "team": ((60, 205, 85), 0.3),
})
UP = np.array([0.0, 1, 0])
FLAT = np.array([1.0, 0, 1])
WATER = 0.12  # height of the water's surface
rng = np.random.default_rng(11)

# --- walls: bundles of pale logs bound with rusty cord ------------------------------------------
SINK = 0.7  # height of a bundle's middle, in radii


def thorn(root, way, length, thick=0.022, material="rust"):
    way = unit(np.asarray(way, float))
    path = [root - way * 0.03, root + way * length * 0.5, root + way * length + UP * length * 0.25]
    model.tube("thorn", material, path, [thick, thick * 0.65, 0.001], 6, smooth=False)


def bundle(points, logs=7, cord=0.42, thorns=0.0):
    """A wall on the ground along (x, y, radius) pixels. `cord` is the spacing of its bindings
    and `thorns` how many stick out per tile of its left side (seen along the path)."""
    path = spline(points, 8, closed=False)
    middle = np.array([at(x, y, SINK * r * PIXEL) for x, y, r in path])
    walked = np.r_[0, np.cumsum(np.linalg.norm(np.diff(middle, axis=0), axis=1))]
    count = max(int(walked[-1] / 0.15), 4)
    where = np.linspace(0, walked[-1], count)
    middle = np.stack([np.interp(where, walked, middle[:, k]) for k in range(3)], 1)
    radius = np.interp(where, walked, path[:, 2]) * PIXEL
    along = unit(np.gradient(middle * FLAT, axis=0))
    side = np.cross(UP, along)

    def around(i, angle, reach):
        return middle[i] + radius[i] * reach * (np.cos(angle) * UP + np.sin(angle) * side[i])

    model.tube("wall_core", "rust", middle, radius * 0.86, 12)
    for angle in np.linspace(-1.95, 1.95, logs):
        start = 0
        while start < count - 1:  # each log is broken in places
            stop = min(start + int(rng.integers(4, 10)), count - 1)
            if count - 1 - stop < 3:
                stop = count - 1
            turn = angle + rng.uniform(-0.08, 0.08) + np.linspace(0, rng.uniform(-0.16, 0.16), stop - start + 1)
            line = np.array([around(i, a, 0.74) for i, a in zip(range(start, stop + 1), turn)])
            thick = radius[start:stop + 1] * rng.uniform(0.27, 0.33)
            thick = thick * (1 + 0.06 * np.sin(np.arange(len(line)) * 1.7 + angle * 3))
            model.tube("log", "ivory" if rng.random() < 0.68 else "tan", line, thick, 6)
            start = stop
    for i in range(1, count - 1):
        if int(where[i] / cord) != int(where[i - 1] / cord):
            lean = rng.uniform(-0.05, 0.05)
            loop = [around(i, a, 1.02) + along[i] * lean * a for a in np.linspace(-2.2, 2.2, 13)]
            model.tube("cord", "rust", loop, 0.016, 5)
    for _ in range(int(thorns * walked[-1])):
        i, a = int(rng.integers(1, count - 1)), rng.uniform(0.9, 1.6)
        thorn(around(i, a, 0.95), side[i] + along[i] * rng.uniform(-0.8, 0.8), rng.uniform(0.05, 0.10))


bundle([(345, 348, 48), (415, 312, 53), (500, 278, 50), (600, 229, 49), (720, 198, 43)], 8)
bundle([(850, 205, 38), (930, 231, 43), (1010, 281, 48), (1090, 332, 46), (1160, 372, 42)], 8)
bundle([(252, 470, 43), (253, 560, 42), (262, 660, 42), (268, 760, 44)], 7)
bundle([(1222, 450, 45), (1229, 540, 46), (1239, 620, 46), (1244, 720, 48)], 8)
for y in (505, 560, 612, 660, 700):  # splinters on the right-hand wall
    thorn(at(1284, y, 0.16), (1, 0.3, rng.uniform(-0.5, 0.5)), 0.08)
bundle([(310, 815, 38), (240, 840, 40), (150, 880, 40)], 7, 0.3)
bundle([(118, 905, 42), (118, 980, 37), (135, 1050, 36), (160, 1095, 38)], 7, 0.26)
bundle([(150, 1115, 32), (200, 1135, 28), (260, 1142, 26), (310, 1150, 28)], 6, 0.3)
bundle([(302, 1165, 17), (299, 1230, 16), (298, 1300, 17)], 5, 0.5)
bundle([(300, 1306, 15), (380, 1312, 14), (465, 1326, 15)], 5, 0.5)
bundle([(465, 1326, 16), (510, 1294, 14), (552, 1256, 15)], 5, 0.5)
bundle([(553, 1258, 13), (558, 1205, 12), (560, 1160, 14)], 5, 0.5, 4)
bundle([(572, 1157, 14), (520, 1142, 15), (430, 1110, 18)], 5, 0.4)
bundle([(490, 980, 22), (580, 982, 20), (680, 976, 21), (780, 970, 24), (880, 972, 22), (1060, 966, 24)], 6, 0.6)
bundle([(1050, 1000, 40), (1090, 985, 38), (1150, 1012, 33), (1220, 1043, 31), (1270, 1050, 28)], 7, 0.45)
bundle([(1250, 1050, 30), (1330, 1018, 26), (1440, 975, 26)], 6, 0.35)
bundle([(1445, 985, 27), (1444, 930, 26), (1436, 870, 24), (1438, 812, 25)], 6, 0.35, 2)
bundle([(1445, 812, 22), (1370, 790, 24), (1290, 762, 25)], 6, 0.35)
for x, y, way in ((1240, 1070, (-0.4, 0, 1)), (1275, 1072, (0.4, 0, 1)), (1325, 1045, (0.8, 0, 0.8)),
                  (1462, 965, (1, 0, 0.3)),
                  (1468, 930, (1, 0.2, 0)), (80, 1045, (-1, 0, 0.3)), (575, 1240, (1, 0, 0.3)), (1458, 800, (1, 0, -0.6))):
    thorn(at(x, y, 0.08), way, 0.08, 0.028)
model.ellipsoid("knob", "tan", at(573, 1157, 0.08), (0.045, 0.06, 0.055), 6, smooth=False)

# --- towers: tubs of staves with a lip, holding water (team colour) or capped in grey -----------
SIDES = 32


def tower(foot, top, height, wide, deep, waist, cap, staves=12, square=2.0, sink=0.03):
    """A tub whose cap is centred on pixel `top` at `height`; `wide` and `deep` are the cap's
    half width and half height in pixels; `foot` is the pixel its base stands on, or None for
    straight below. Returns a function giving points on its side."""
    peak = at(*top, height)
    root = peak * FLAT if foot is None else at(*foot)
    radii = np.array([wide * PIXEL, deep * PIXEL / at.sin])
    angle = np.linspace(0, 2 * np.pi, SIDES, endpoint=False)

    def ring(h, scale):
        c, s = np.cos(angle), np.sin(angle)
        round_ = (np.abs(c) ** square + np.abs(s) ** square) ** (-1 / square) * (1 + 0.035 * np.sin(3 * angle + wide))
        middle = root + (peak - root) * h / height
        return np.stack([middle[0] + c * round_ * scale * radii[0], np.full(SIDES, h),
                         middle[2] + s * round_ * scale * radii[1]], 1)

    levels = [(0, waist * 1.12), (0.12, waist * 1.03), (0.5, waist), (0.78, (1 + waist) / 2), (0.9, 1.08)]

    def side(turn, h, out=0.0):
        scale = np.interp(h / height, *zip(*levels)) + out
        i = int(round(turn / (2 * np.pi) * SIDES)) % SIDES
        return ring(h, scale)[i]

    rings = [ring(t * height, s) for t, s in levels]
    model.solid("tower", "tan", np.concatenate(rings + [ring(height * 0.9, 0)]), ring_faces(len(rings) + 1, SIDES))
    lip = [ring(height * 0.86, 1.04), ring(height * 0.9, 1.16), ring(height - 0.01, 1.17), ring(height + 0.012, 1.11),
           ring(height + 0.01, 1.02), ring(height - sink, 0.98), ring(height - sink, 0.5), ring(height * 0.86, 0.5)]
    model.solid("tower_lip", "ivory", np.concatenate(lip), ring_faces(len(lip), SIDES, True))
    disc = np.vstack([ring(height - sink + 0.004, 0.99), [peak + UP * (0.004 - sink)]])
    model.add("tower_cap", cap, disc, [((i + 1) % SIDES, i, SIDES) for i in range(SIDES)])
    for k in range(staves):
        turn = 2 * np.pi * (k + 0.3) / staves
        line = [side(turn, t * height, 0.03) for t in np.linspace(0.02, 0.88, 4)]
        model.tube("stave", "ivory" if k % 3 else "rust", line, wide * PIXEL * (0.16 if k % 3 else 0.09), 6)
    for t in (0.3, 0.68):
        loop = [side(a, t * height, 0.13) for a in angle]
        model.tube("tower_band", "rust", loop, 0.013, 5, closed=True)
    return side


west = tower(None, (280, 395), 0.46, 88, 66, 0.80, "team", 16)
north = tower(None, (783, 187), 0.46, 80, 45, 0.72, "team", 16)
east = tower(None, (1187, 410), 0.46, 70, 48, 0.78, "team", 14)
tower(None, (1244, 742), 0.42, 43, 42, 0.95, "team", 12, 5)
tower(None, (124, 884), 0.46, 52, 35, 0.86, "grey")
tower(None, (155, 1083), 0.40, 46, 32, 0.88, "grey")
tower(None, (309, 1133), 0.34, 42, 25, 0.95, "grey")
tower(None, (432, 1085), 0.36, 38, 23, 0.95, "grey")
tower(None, (299, 1290), 0.20, 24, 15, 0.95, "grey", 8, sink=0.01)
tower(None, (465, 1323), 0.13, 21, 14, 1.0, "grey", 8, sink=0.01)
tower(None, (1100, 915), 0.42, 40, 29, 0.95, "grey")
tower(None, (1440, 811), 0.24, 23, 13, 0.95, "grey", 8, sink=0.01)
tower(None, (1443, 932), 0.24, 23, 19, 0.95, "grey", 8, sink=0.01)
model.boulder("tower_stone", "ivory", at(1070, 930, 0.36), (0.055, 0.05, 0.05), seed=3)
for side, turns, height in ((west, (2.3, 2.6, 2.9, 3.2, 3.6, 4.0, 4.3, 4.6, 5.0), 0.40),
                            (east, (-1.0, -0.7, -0.35, 0.0, 0.35), 0.40)):
    for turn in turns:  # splintered brackets round the outer side
        way = np.array([np.cos(turn), rng.uniform(-0.1, 0.3), np.sin(turn)])
        thorn(side(turn, height, 0.05), way, rng.uniform(0.10, 0.17), 0.045, "tan" if rng.random() < 0.5 else "rust")
        thorn(side(turn, height * 0.45, 0.0), way, rng.uniform(0.10, 0.18), 0.05, "ivory" if rng.random() < 0.6 else "rust")
for x, y, radii, seed in ((160, 432, (0.10, 0.13, 0.10), 31), (185, 465, (0.09, 0.10, 0.09), 32),
                          (225, 322, (0.09, 0.08, 0.06), 33),
                          (1285, 445, (0.07, 0.09, 0.07), 34), (320, 312, (0.09, 0.08, 0.06), 35)):  # their gnarled roots
    model.boulder("tower_root", "tan", at(x, y, 0.22), radii, seed)
thorn(at(1205, 350, 0.44), (0.25, 1, -0.2), 0.10, 0.03, "ivory")

# --- knots of lashed timber where the walls meet ------------------------------------------------


def knot(x, y, wide, deep, height, count):
    """A heap of stones and short logs lashed together round a pixel of the ground."""
    middle = at(x, y)
    model.boulder("knot", "tan", middle, (wide * 0.92, height * 0.62, deep * 0.92), seed=x)
    for k in range(count):
        a, reach = k * 2.4, ((k + 0.5) / count) ** 0.5
        spot = middle + np.array([np.cos(a) * reach * wide, 0, np.sin(a) * reach * deep]) * 0.8
        top = height * (1 - 0.35 * reach**2)
        if k % 2:
            size = np.array([0.085, 0.075, 0.085]) * rng.uniform(0.8, 1.2)
            model.boulder("knot_stone", "ivory" if k % 5 else "tan", spot + UP * (top - 0.11), size, seed=x + k)
        else:
            way = unit(np.array([rng.uniform(-1, 1), rng.uniform(-0.25, 0.25), rng.uniform(-1, 1)])) * wide * 0.55
            thick = rng.uniform(0.035, 0.055)
            log = [spot + UP * (top - 0.04) + way * t for t in (-1, 0, 1)]
            model.tube("knot_log", "ivory" if k % 3 else "tan", log, [thick, thick, thick * 0.8], 7, smooth=False)
    for k in range(3):  # cords thrown over it
        turn = k * 2.1 + 0.4
        way = np.array([np.cos(turn), 0, np.sin(turn)])
        loop = [middle + way * [wide, 0, deep] * 0.98 * np.cos(t) + np.cross(UP, way) * 0.05 * (k - 1)
                + UP * height * 1.02 * np.sin(t) ** 0.6 for t in np.linspace(0, np.pi, 13)]
        model.tube("knot_cord", "rust", loop, 0.014, 5)


knot(288, 822, 0.27, 0.24, 0.36, 22)
knot(332, 858, 0.10, 0.07, 0.24, 6)
knot(472, 985, 0.19, 0.27, 0.36, 22)
knot(458, 1055, 0.12, 0.14, 0.28, 8)
knot(1262, 1062, 0.13, 0.09, 0.16, 7)
knot(905, 1060, 0.14, 0.20, 0.34, 10)  # joins the diving tower to the front wall
knot(1010, 1050, 0.17, 0.20, 0.34, 10)
model.boulder("wall_stone", "ivory", at(1275, 1018, 0.08), (0.12, 0.10, 0.09), seed=8)
for x, y, radii, seed in ((765, 968, (0.17, 0.10, 0.07), 21), (815, 962, (0.13, 0.13, 0.06), 22)):
    model.boulder("wall_stone", "tan", at(x, y, 0.08), radii, seed)

# --- bare branches: the bridge over the left inlet and the twigs by the right one ---------------
BRANCHES = (  # material, [(x, y, height)], radii in tiles
    ("ivory", [(300, 748, 0.26), (350, 738, 0.33), (410, 711, 0.44), (442, 748, 0.42), (467, 805, 0.38), (468, 895, 0.30)],
     (0.075, 0.055, 0.060, 0.055, 0.062, 0.075)),
    ("tan", [(415, 716, 0.43), (425, 755, 0.41), (452, 810, 0.37), (455, 895, 0.29)], (0.02, 0.035, 0.035, 0.04)),
    ("tan", [(460, 785, 0.40), (485, 770, 0.48), (493, 735, 0.60), (497, 688, 0.78)], (0.045, 0.035, 0.018, 0.003)),
    ("tan", [(1044, 950, 0.25), (1043, 880, 0.45), (1049, 805, 0.68), (1048, 733, 0.92)], (0.05, 0.036, 0.032, 0.018)),
    ("ivory", [(1046, 815, 0.66), (1066, 790, 0.72), (1102, 766, 0.82)], (0.026, 0.022, 0.014)))
for material, points, radii in BRANCHES:
    path = spline([at(*p) for p in points], 6, closed=False)
    model.tube("branch", material, path, np.interp(np.linspace(0, 1, len(path)), np.linspace(0, 1, len(radii)), radii), 8)
for x, y, height, thick in ((405, 715, 0.44, 0.062), (468, 790, 0.39, 0.066), (1047, 806, 0.68, 0.036)):
    a = np.linspace(0, 2 * np.pi, 12, endpoint=False)
    model.tube("branch_cord", "rust", at(x, y, height) + np.stack([np.cos(a), 0.35 * np.sin(a), np.sin(a)], 1) * thick,
               0.014, 5, closed=True)

# --- pointed window frames behind the north tub -------------------------------------------------
FRAME = 185  # the pixel row their feet stand on


def frame(material, points, radii):
    """A bar in the upright plane of the frames."""
    path = spline([at(x, y, (FRAME - y) * PIXEL / at.cos) for x, y in points], 6, closed=False)
    model.tube("frame", material, path, np.interp(np.linspace(0, 1, len(path)), np.linspace(0, 1, len(radii)), radii), 7)


frame("ivory", [(684, 184), (684, 120), (684, 72)], (0.032, 0.024, 0.02))
frame("rust", [(750, 184), (752, 120), (748, 80), (742, 45)], (0.03, 0.024, 0.028, 0.018))
frame("ivory", [(800, 184), (798, 130), (799, 90), (800, 48)], (0.034, 0.026, 0.03, 0.006))
frame("ivory", [(868, 184), (868, 130), (866, 88)], (0.05, 0.036, 0.024))
frame("rust", [(880, 184), (880, 120), (880, 72)], (0.022, 0.016, 0.01))
frame("rust", [(684, 75), (692, 50), (709, 38), (730, 44), (746, 50), (754, 80)], (0.022, 0.024, 0.026, 0.026, 0.026, 0.02))
frame("rust", [(752, 78), (766, 60), (782, 70), (799, 88)], (0.022, 0.018, 0.022, 0.024))
frame("rust", [(799, 88), (818, 68), (842, 46), (860, 66), (867, 92)], (0.024, 0.022, 0.022, 0.022, 0.022))
frame("rust", [(712, 140), (728, 128), (752, 108)], (0.05, 0.045, 0.02))

# --- diving tower: a leaning hut on a stone slab, and the team-colour board ---------------------
TOP = 1.12  # height of its deck
hut = tower((950, 1172), (992, 1042), TOP, 62, 36, 1.12, "grey", 18, sink=0.01)
model.lathe("hut_slab", "ivory", at(948, 1190), [
    (0, 0), (0.34, 0), (0.365, 0.05), (0.355, 0.11), (0.30, 0.14), (0, 0.14)], 13)
wide = np.array([0.02, 0.06, 0.08, 0.085, 0.085, 0.08, 0.06, 0.02])
for turn in (1.15, 1.95):  # windows in front, in rusty frames
    pane = [hut(turn, h, 0.16) for h in np.linspace(0.30, 0.72, 8)]
    model.tube("hut_window", "grey_dark", pane, wide, 10, flatten=[0, 0.2, 1])
    model.tube("hut_window", "grey", np.array(pane) + [0.012, 0, 0.022], wide * 0.7, 10, flatten=[0, 0.2, 1])
for turn in (0.75, 1.55, 2.35, 3.4, 4.6, 5.8):  # uprights
    post = [hut(turn, h, 0.2) for h in np.linspace(0.02, 0.95, 9)]
    model.tube("hut_post", "tan", post, 0.05 * (1 + 0.15 * np.sin(np.arange(9) * 2.0 + turn)), 7, smooth=False)
for height, out, thick, material in ((0.24, 0.24, 0.035, "rust"), (0.80, 0.24, 0.045, "rust"), (0.90, 0.28, 0.035, "ivory")):
    loop = [hut(a, height + 0.02 * np.sin(3 * a), out) for a in np.linspace(0, 2 * np.pi, SIDES, endpoint=False)]
    model.tube("hut_beam", material, loop, thick, 7, closed=True)
eave = [hut(1.3, 0.86, 0.3), hut(0.7, 0.88, 0.34), at(1062, 1078, 0.88), at(1086, 1086, 0.82), at(1086, 1106, 0.76)]
model.tube("hut_horn", "rust", spline(eave, 6, closed=False), np.linspace(0.05, 0.006, 25), 7)
for turn, height in ((2.9, 0.35), (3.1, 0.7), (0.2, 0.35), (0.0, 0.6), (3.3, 0.9), (2.7, 0.15),
            (0.35, 0.12)):
    thorn(hut(turn, height, 0.2), (np.cos(turn), 0.1, 0.4), 0.09, 0.035)

tail, tip = at(980, 1022, TOP + 0.05), at(888, 842, TOP + 0.07)
across = unit(np.cross(tip - tail, UP))
corners = [[tail + (tip - tail) * t + across * s * w + UP * d for s, d in ((1, 0.02), (1, -0.02), (-1, -0.02), (-1, 0.02))]
           for t, w in ((0, 0.075), (0.3, 0.062), (1, 0.038))]
model.loft("board", "team", corners[0], corners[1])
model.loft("board", "team", corners[1], corners[2])
model.loft("board_mount", "rust", *[[tail + across * s * 0.09 + (tip - tail) * t + UP * d for s, t in
                                     ((1, -0.03), (1, 0.12), (-1, 0.12), (-1, -0.03))] for d in (-0.06, -0.02)])

# --- water, and the team-colour streams running over it -----------------------------------------


def surface(centre, points):
    """Water inside an outline of pixels, all of it in sight of `centre`."""
    outline, middle = np.array([at(x, y, WATER) for x, y in points]), at(*centre, WATER)
    n, inner = len(outline), middle + (outline - middle) * 0.6
    faces = np.array(ring_faces(2, n) + [(2 * n, i, (i + 1) % n) for i in range(n)])
    vertices = np.vstack([inner, outline, middle])
    a, b, c = np.moveaxis(vertices[faces], 1, 0)
    faces = np.where((np.cross(b - a, c - a)[:, 1] > 0)[:, None], faces, faces[:, ::-1])
    model.add("water", "water", vertices, faces[:2 * n])
    model.add("water", "water_light", vertices, faces[2 * n:])


surface((740, 620), [(280, 440), (430, 325), (600, 250), (783, 210), (900, 235), (1010, 290),
        (1187, 440), (1230, 600),
                     (1235, 740), (1200, 830), (1100, 925), (1045, 958), (800, 962), (500, 968), (470, 900), (400, 850),
                     (300, 780), (255, 600)])
surface((315, 960), [(300, 790), (420, 780), (475, 850), (470, 960), (460, 1060), (430, 1120),
        (310, 1145), (190, 1130),
                     (145, 1080), (120, 990), (130, 900), (210, 850)])
surface((420, 1220), [(300, 1110), (430, 1080), (560, 1160), (556, 1250), (465, 1322), (300, 1300)])
surface((1290, 900), [(1230, 760), (1300, 770), (1435, 810), (1440, 930), (1430, 970),
        (1270, 1045), (1220, 1040), (1150, 1010),
                      (1095, 940), (1120, 800)])


def stream(points):
    """A streak on the water along (x, y, half width in pixels, height over the water)."""
    path = spline(points, 7, closed=False)
    middle = np.array([at(x, y, WATER + 0.008 + max(h, 0)) for x, y, _, h in path])
    along = np.gradient(middle * FLAT, axis=0)
    side = np.cross(UP, unit(along)) * (path[:, 2] * PIXEL)[:, None]
    n = len(path)
    vertices = np.concatenate([middle + side, middle, middle - side]) + np.repeat([[0], [1], [0]], n, 0) * UP * 0.006
    faces = [f for row in (0, n) for i in range(n - 1)
             for f in ((row + i, row + i + 1, row + n + i), (row + i + 1, row + n + i + 1, row + n + i))]
    a, b, c = np.moveaxis(vertices[np.array(faces)], 1, 0)
    faces = np.array(faces)
    model.add("stream", "team", vertices, faces if np.cross(b - a, c - a)[:, 1].sum() > 0 else faces[:, ::-1])


stream([(798, 243, 38, 0.30), (797, 268, 34, 0.15), (795, 290, 24, 0.03), (790, 312, 13, 0), (800, 350, 12, 0),
        (781, 410, 13, 0), (792, 455, 10, 0),
        (806, 490, 7, 0), (796, 512, 6, 0)])
stream([(352, 448, 36, 0.28), (384, 465, 32, 0.06), (420, 478, 14, 0), (452, 514, 12, 0),
        (488, 516, 13, 0), (515, 553, 11, 0),
        (556, 574, 8, 0), (562, 606, 6, 0), (580, 613, 6, 0)])
stream([(1104, 442, 14, 0.24), (1086, 470, 14, 0.04), (1062, 520, 11, 0), (1040, 580, 14, 0),
        (1000, 602, 13, 0), (935, 618, 9, 0),
        (918, 650, 6, 0), (890, 656, 5, 0)])
stream([(1142, 484, 16, 0.24), (1132, 512, 14, 0.04), (1098, 556, 12, 0), (1050, 574, 12, 0),
        (1020, 600, 10, 0)])
stream([(1188, 792, 20, 0.12), (1165, 768, 13, 0), (1100, 737, 13, 0), (1050, 763, 13, 0),
        (960, 762, 12, 0), (905, 750, 7, 0),
        (880, 764, 6, 0), (868, 758, 5, 0)])
stream([(1192, 790, 18, 0.12), (1200, 820, 17, 0), (1200, 890, 14, 0), (1235, 926, 14, 0),
        (1292, 926, 14, 0), (1308, 880, 13, 0),
        (1290, 853, 12, 0), (1258, 855, 11, 0), (1258, 892, 11, 0)])

for pieces in model.parts.values():  # nothing reaches below the ground
    for triangles, _ in pieces:
        triangles[..., 1] = np.maximum(triangles[..., 1], 0)
model.save(HERE / "pool1b0.glb")
