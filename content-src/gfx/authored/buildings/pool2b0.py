#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Swimming pool level 3 (pool2b0), modelled by hand from its HD sprite.

`at(x, y, height)` takes a pixel of the 768 px HD sprite enlarged to 1536 px, and a
height in map tiles, so a part moves by pointing at a new place in the art. The back
is invented: the sprite does not show it. README.md beside this file has the steps.

    python content-src/gfx/authored/buildings/pool2b0.py    # rewrites pool2b0.glb
"""
import sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[3] / "tools/artwork"))
from building_mesh import Model, SpriteView, ring_faces, spline, unit  # noqa: E402

at = SpriteView(1536, tiles=6)
PIXEL = 6 / 1536  # tiles
model = Model("pool_level_3", {
    "white": ((192, 192, 195), 0.35),
    "grey": ((142, 142, 146), 0.5),
    "dark": ((66, 66, 70), 0.8),
    "brass": ((198, 140, 86), 0.4),
    "brass_dark": ((142, 96, 56), 0.5),
    "water": ((50, 122, 168), 0.15),
    "water_deep": ((50, 117, 163), 0.15),
    "foam": ((130, 172, 196), 0.4),
    "team": ((60, 205, 85), 0.3),
})
UP = np.array([0.0, 1, 0])
FLAT = np.array([1.0, 0, 1])
WATER = 0.12  # height of the water's surface
CIRCLE = np.linspace(0, 2 * np.pi, 32, endpoint=False)


def disc(radius, height=0.0, deep=None):
    """A level circle of points."""
    return np.stack([radius * np.cos(CIRCLE), 0 * CIRCLE + height, (deep or radius) * np.sin(CIRCLE)], 1)


# --- pipes --------------------------------------------------------------------------------------
SINK = 0.8  # height of a pipe's middle, in radii: its underside is flat on the ground
DOWN = np.array([0, -at.cos, at.sin])    # down the screen
TOWARD = np.array([0, at.sin, at.cos])  # toward the viewer


def tube(material, name, middle, radius, sides=20):
    """A pipe with round ends through points in space, cut off at the ground."""
    middle, along = np.asarray(middle), unit(np.gradient(middle, axis=0))
    ends = np.linspace(np.pi / 2, 0.3, 5)
    middle = np.concatenate([[middle[0] - along[0] * radius[0] * np.sin(t) for t in ends], middle,
                             [middle[-1] + along[-1] * radius[-1] * np.sin(t) for t in ends[::-1]]])
    radius = np.concatenate([radius[0] * np.cos(ends), radius, radius[-1] * np.cos(ends[::-1])])
    model.tube(name, material, middle, np.maximum(radius, 1e-4), sides)


class Pipe:
    """A white pipe along (x, y, radius) pixels, lying on the ground, or with its middle at a
    fourth value, a height in tiles."""

    def __init__(self, points, sides=20):
        points = [(*p, SINK * p[2] * PIXEL)[:4] for p in points]
        path = spline(points, 12, closed=False)
        middle = np.array([at(x, y, h) for x, y, _, h in path])
        walked = np.r_[0, np.cumsum(np.linalg.norm(np.diff(middle, axis=0), axis=1))]
        self.count = max(int(walked[-1] / 0.05), 6)
        where = np.linspace(0, walked[-1], self.count)
        self.middle = np.stack([np.interp(where, walked, middle[:, k]) for k in range(3)], 1)
        self.radius = np.interp(where, walked, path[:, 2]) * PIXEL
        self.along = unit(np.gradient(self.middle, axis=0))
        tube("white", "pipe", self.middle, self.radius, sides)

    def nearest(self, x, y):
        aim = np.array([x, y]) * PIXEL - 3
        return int(np.argmin(np.hypot(self.middle[:, 0] - aim[0], self.middle @ DOWN - aim[1])))

    def band(self, x, y, half=12, grow=1.13, material="brass"):
        """A collar round the pipe near a pixel, `half` pixels long each way."""
        i, reach = self.nearest(x, y), half * PIXEL
        path = [self.middle[i] + self.along[i] * reach * t for t in (-1, -0.9, 0.9, 1)]
        model.tube("collar", material, path, self.radius[i] * np.array([grow - 0.05, grow, grow, grow - 0.05]), 22)

    def face(self, x, y, lift=0.0):
        """The point of the pipe seen at a pixel, and the way it faces."""
        i = self.nearest(x, y)
        across, down = x * PIXEL - 3 - self.middle[i, 0], y * PIXEL - 3 - self.middle[i] @ DOWN
        off = np.array([across, 0, 0]) + down * DOWN
        size = np.linalg.norm(off) / self.radius[i]
        off = off / max(size, 1e-6) * min(size, 0.93) / self.radius[i]
        facing = off + TOWARD * np.sqrt(max(1 - off @ off, 0))
        return self.middle[i] + facing * (self.radius[i] + lift), facing

    def holes(self, *pixels, material="dark", size=0.024):
        for x, y in pixels:
            spot, facing = self.face(x, y, 0.004)
            model.tube("hole", material, [spot - facing * 0.02, spot + facing * 0.004], size, 8)

    def panel(self, start, stop, low, high, material="brass"):
        """A plate on the pipe between two pixels; `low` to `high` are angles from the top,
        positive toward the viewer."""
        i, j = sorted((self.nearest(*start), self.nearest(*stop)))
        rows = []
        for k in range(i, j + 1):
            side = unit(np.cross(self.along[k], UP))
            if k == i:  # which side is nearer the viewer; kept along the plate
                turn = 1 if side[2] + 0.2 * side[0] > 0 else -1
            side = side * turn
            crown = np.cross(side, self.along[k])
            crown = crown * np.sign(crown[1])
            rows.append([self.middle[k] + self.radius[k] * 1.03 * (np.cos(a) * crown + np.sin(a) * side)
                         for a in np.linspace(low, high, 8)])
        sheet("panel", material, rows)


def sheet(name, material, rows):
    """A surface through rows of points, seen from above."""
    rows = np.asarray(rows)
    corner = np.arange(rows.shape[0] * rows.shape[1]).reshape(rows.shape[:2])
    a, b, c, d = (k.ravel() for k in (corner[:-1, :-1], corner[:-1, 1:], corner[1:, :-1], corner[1:, 1:]))
    faces, points = np.concatenate([np.stack([a, b, c], 1), np.stack([b, d, c], 1)]), rows.reshape(-1, 3)
    p, q, r = np.moveaxis(points[faces], 1, 0)
    model.add(name, material, points, faces if np.cross(q - p, r - p)[:, 1].sum() > 0 else faces[:, ::-1])


def rod(material, points, radius, sides=8, steps=6):
    """A thin bar through (x, y, height) points."""
    model.tube("rod", material, spline([at(*p) for p in points], steps, closed=False), radius, sides)


def block(name, material, corners, low, high):
    """An upright block whose top has these four pixel corners at height `high`."""
    top = [at(x, y, high) for x, y in corners]
    model.loft(name, material, [p * FLAT + UP * low for p in top], top)
    return top


def post(x, y, wide, deep, height):
    """An upright stub of pipe with an oval grey lid in a brass rim; (x, y) is the lid's middle."""
    lid, w, d = at(x, y, height), wide * PIXEL, deep * PIXEL / at.sin
    sides = ((0, 0.92), (height * 0.5, 0.92), (height - 0.03, 0.97), (height, 0.9))
    rings = [lid * FLAT + disc(w * s, h, d * s) for h, s in sides]
    model.solid("post", "white", np.concatenate(rings + [lid + disc(1e-4)]), ring_faces(5, 32))
    model.tube("post_rim", "brass", lid + disc(w, 0, d), 0.034, 8, closed=True)
    rings = [lid + disc(w * s, h, d * s) for h, s in ((-0.02, 0.92), (0.016, 0.88), (0.022, 0.001))]
    model.solid("post_lid", "grey", np.concatenate(rings), ring_faces(3, 32))


# The big pool's back.
arc = Pipe([(393, 492, 27), (420, 463, 31), (490, 412, 34), (580, 380, 36), (705, 365, 37), (840, 371, 36),
        (960, 400, 36),
            (1060, 445, 38), (1140, 505, 38)])
arc.band(418, 465, 9)
arc.band(705, 365, 31)
arc.band(1070, 452, 16)
arc.panel((1085, 465), (1130, 495), 0.5, 1.1)

# The small pool at the back left.
upper = Pipe([(415, 425, 20), (398, 375, 20), (335, 338, 19), (240, 335, 18), (150, 365, 18), (95, 420, 19),
        (76, 480, 20),
              (98, 540, 21), (140, 572, 23), (215, 578, 24), (292, 580, 25)], 16)
for x, y, half in ((235, 335, 10), (88, 430, 13), (135, 570, 12)):
    upper.band(x, y, half, 1.4)
upper.holes((72, 458), (79, 494), (99, 526), size=0.022)
post(299, 562, 27, 16, 0.26)
rod("brass", [(232, 303, 0.02), (234, 312, 0.18), (238, 372, 0.12)], 0.045)

# The left side, down to its elbow, and the pool below it.
left = Pipe([(288, 602, 27), (258, 645, 30), (238, 700, 36), (226, 790, 38), (228, 870, 37), (246, 925, 38),
        (272, 975, 41),
             (283, 1018, 42), (235, 1036, 36), (170, 1052, 40), (112, 1095, 44), (92, 1165, 44), (108, 1235, 44),
             (155, 1300, 44), (220, 1340, 44), (300, 1345, 42)])
left.band(243, 688, 20, 1.18)
left.band(240, 912, 18, 1.18)
left.band(150, 1062, 6, 1.09)
left.band(100, 1222, 13, 1.07)
left.band(206, 1335, 5, 1.08)
left.panel((290, 600), (262, 642), -0.7, 0.9, "grey")
left.panel((205, 1040), (145, 1066), -0.6, 0.3, "grey")
left.panel((229, 720), (222, 890), 0.15, 0.32, "grey")
left.holes((203, 762), (200, 800), (203, 835), (205, 880))
left.holes((101, 1077), (80, 1111), (67, 1155), (66, 1206), (102, 1263), (135, 1304), (181, 1334),
        (238, 1314), (224, 1350),
           (228, 1382), (301, 1320), size=0.03)
model.ellipsoid("bump", "brass", left.face(232, 780)[0], (0.065, 0.06, 0.085), 10)

lower = Pipe([(278, 1375, 27), (276, 1440, 27), (300, 1495, 28), (350, 1532, 29), (410, 1540, 29), (480, 1530, 28),
              (535, 1492, 26), (564, 1440, 25), (562, 1392, 23), (530, 1350, 22), (490, 1325, 24), (450, 1300, 32)])
lower.band(276, 1402, 9, 1.12)
lower.band(342, 1528, 12, 1.12)
lower.band(528, 1500, 10, 1.12)
lower.band(515, 1340, 10, 1.15)
lower.band(478, 1316, 7, 1.2)
lower.panel((400, 1540), (500, 1524), 0.2, 1.0)
rod("brass", [(525, 1400, 0.10), (545, 1382, 0.24), (575, 1384, 0.24), (592, 1410, 0.12),
              (602, 1440, 0.05), (616, 1442, 0.04)],
    np.linspace(0.05, 0.065, 31))

# The front, with a bulb and a column at its left end.
front = Pipe([(470, 1225, 44), (540, 1236, 47), (610, 1245, 51), (720, 1255, 52), (820, 1256, 50), (920, 1245, 47)])
front.band(600, 1243, 30, 1.11)
front.holes((806, 1283), (863, 1280), size=0.032)
front.panel((782, 1256), (812, 1256), -0.9, -0.25)
column = Pipe([(441, 1172, 46, 0.36), (437, 1215, 46, 0.32), (433, 1280, 47, 0.20), (440, 1292, 46, 0.17)])
rod("white", [(870, 1202, 0.2), (905, 1206, 0.2)], 0.03)

# The right side: a post, a pipe from the machine, the round pool and the arm to the diving tower.
right = Pipe([(1258, 715, 41, 0.22), (1262, 790, 38), (1260, 870, 37), (1250, 925, 36)])
right.panel((1258, 735), (1260, 775), -0.25, 0.15, "grey")
right.panel((1262, 830), (1260, 885), -0.25, 0.1, "grey")
post(1240, 930, 39, 30, 0.44)
claw = [(1212, 806, 0.10), (1232, 792, 0.27), (1272, 786, 0.36), (1308, 803, 0.27), (1324, 840, 0.12),
        (1332, 868, 0.05), (1352, 866, 0.04)]
rod("brass", claw, np.linspace(0.075, 0.045, 37), 12)
circle = Pipe([(1262, 978, 24), (1310, 975, 27), (1385, 992, 30), (1440, 1040, 32), (1462, 1110, 33),
        (1450, 1180, 36),
               (1395, 1236, 42), (1310, 1257, 42), (1225, 1238, 41), (1165, 1190, 36), (1140, 1135, 36)])
circle.band(1272, 976, 6, 1.2)
circle.band(1450, 1042, 12, 1.12)
circle.band(1280, 1256, 28, 1.08)
circle.band(1146, 1138, 7, 1.12)
circle.panel((1335, 978), (1425, 1010), -0.5, 0.6)
circle.panel((1462, 1100), (1450, 1170), -0.5, 0.35)
circle.panel((1160, 1175), (1235, 1240), -0.9, 0.2)
post(1133, 1094, 41, 32, 0.46)
arm = Pipe([(985, 1215, 40), (1045, 1190, 40), (1110, 1150, 38)])
arm.panel((1035, 1195), (1090, 1165), -0.1, 1.1)
arm.panel((985, 1215), (1040, 1192), -1.3, -0.5, "grey")

# Hatches on the pipes: a box with a round port in front.
for x, y, half, tall, port in ((721, 1284, 43, 0.33, (717, 1298, 30)), (1384, 1268, 32, 0.26, (1392, 1272, 19))):
    block("hatch", "grey", [(x - half, y - 44), (x + half, y - 44), (x + half, y), (x - half, y)], 0.0, tall)
    block("hatch_lid", "white", [(x - half * 0.75, y - 27), (x + half * 0.75, y - 27), (x + half * 0.75, y - 7),
                                 (x - half * 0.75, y - 7)], tall, tall + 0.03)
    front_z = at(x, y, tall)[2]
    middle = np.array([at(port[0], 0)[0], tall * 0.48, front_z + 0.01])
    face = disc(port[2] * PIXEL)[:, [0, 2, 1]]
    model.tube("port", "brass", middle + face, 0.03, 8, closed=True)
    model.tube("port_glass", "white", [middle - [0, 0, 0.02], middle + [0, 0, 0.015]], port[2] * PIXEL * 0.85, 20)

# --- column head: two boxes, a brass dial and the net beside them -------------------------------
HEAD = 0.80
head = block("head", "white", [(390, 1122), (494, 1112), (498, 1158), (394, 1168)], 0.42, HEAD)
trim = [head[0], head[3] - UP * 0.10, (head[2] + head[3]) / 2 - UP * 0.17, head[2] - UP * 0.10, head[1]]
model.tube("head_trim", "brass", spline(trim, 6, closed=False), 0.035, 8)
for x in (408, 456):
    rod("brass", [(x, 1180, 0.62), (x, 1200, 0.50)], 0.03)
block("head_well", "dark", [(412, 1130), (452, 1130), (452, 1155), (412, 1155)], HEAD - 0.02, HEAD + 0.006)
block("head_step", "grey", [(430, 1134), (450, 1134), (450, 1153), (430, 1153)], HEAD, HEAD + 0.012)
block("head_top", "white", [(406, 1060), (472, 1052), (480, 1068), (410, 1074)], 0.42, 1.0)
dial = at(431, 1088, 0.90)
model.tube("dial", "brass", [dial - [0, 0, 0.06], dial + [0, 0.008, 0.02]], 0.10, 24)
model.tube("dial_ring", "brass_dark", dial + [0, 0, 0.02] + disc(0.075)[:, [0, 2, 1]], 0.012, 6, closed=True)
model.tube("dial_ring", "brass_dark", dial + [0, 0, 0.02] + disc(0.035)[:, [0, 2, 1]], 0.012, 6, closed=True)
block("head_plate", "brass", [(458, 1062), (476, 1060), (482, 1071), (462, 1073)], 0.75, 1.01)

ladder = ([(486, 1136, 0.80), (500, 1150, 0.70), (505, 1190, 0.52), (506, 1240, 0.44), (505, 1292, 0.12)],
          [(503, 1130, 0.80), (528, 1158, 0.66), (538, 1195, 0.52), (540, 1240, 0.44), (538, 1294, 0.12)])
for rail in ladder:
    rod("brass", rail, 0.032)
near, far = (spline([at(*p) for p in rail], 6, closed=False) for rail in ladder)
for i in (8, 12, 16, 20, 23):
    model.tube("rung", "brass", [near[i], far[i]], 0.026, 8)
NET = [(505, 1132), (538, 1130), (576, 1133), (583, 1160), (560, 1186), (538, 1180), (520, 1165),
        (541, 1152), (556, 1150)]
for i, j in ((0, 1), (1, 2), (2, 3), (3, 4), (4, 5), (5, 6), (6, 0), (6, 7), (7, 1), (7, 8), (8, 2), (8, 3),
        (7, 5), (8, 4)):
    rod("brass", [(*NET[i], 0.46), (*NET[j], 0.46)], 0.022, 7)
for i in (2, 3):
    rod("brass", [(*NET[i], 0.46), (NET[i][0], NET[i][1] + 44, 0.12)], 0.022, 7)

# --- diving tower: a drum on a flared skirt, its deck, the board and the stairs -----------------
DECK = 1.10
drum = at(961, 1232, DECK) * FLAT
FLARE = ((107, 0.03), (90, 0.14), (72, 0.27), (62, 0.36))  # (radius in pixels, height) of the skirt


def skirt(height):
    """The skirt's axis: it stands a little to the right of the drum."""
    return drum + [9 * PIXEL * (1 - height / 0.36), height, 0]


rings = [skirt(h) + disc(max(r * PIXEL, 1e-4)) for r, h in ((0, 0), (107, 0), *FLARE, (0, 0.36))]
model.solid("skirt", "white", np.concatenate(rings), ring_faces(len(rings), 32))
DRUM = ((0, 0.3), (60, 0.3), (61, 0.90), (70, 0.94), (72, DECK), (0, DECK))
model.lathe("drum", "white", drum, [(r * PIXEL, h) for r, h in DRUM])
model.lathe("deck", "grey", drum, [(0, DECK), (0.25, DECK), (0.25, DECK + 0.012), (0, DECK + 0.012)])
model.tube("deck_rim", "brass", drum + disc(72 * PIXEL, DECK), 0.036, 10, closed=True)
model.tube("deck_rim", "grey", drum + disc(69 * PIXEL, 0.93), 0.022, 8, closed=True)
model.tube("skirt_ring", "brass", drum + disc(64 * PIXEL, 0.34), 0.038, 10, closed=True)
for turn in (0.95, 2.45, 4.0, 5.4):  # brass strips down the skirt
    way, side = np.array([np.cos(turn), 0, np.sin(turn)]), np.array([-np.sin(turn), 0, np.cos(turn)])
    sheet("skirt_strip", "brass", [[skirt(h) + way * (r * PIXEL + 0.010) + side * s * r * PIXEL * 0.17 + UP * 0.012
                                    for s in (-1, 0, 1)] for r, h in FLARE])
for turn in (0.35, 1.6, 2.0, 3.2, 4.7, 5.9):  # seams
    way = np.array([np.cos(turn), 0, np.sin(turn)])
    model.tube("skirt_seam", "grey", [skirt(h) + way * r * PIXEL + UP * 0.004 for r, h in FLARE[:3]], 0.009, 5)
window = [drum + np.array([np.cos(a), 0, np.sin(a)]) * 61.5 * PIXEL + UP * (0.65 + 0.17 * np.sin(t)) for t, a in
          zip(CIRCLE, 1.78 + 0.46 * np.sign(np.cos(CIRCLE)) * np.abs(np.cos(CIRCLE)) ** 0.6)]
model.tube("window_rim", "dark", window, 0.018, 7, closed=True)
pane = np.array([np.cos(1.68), 0, np.sin(1.68)]) * 60 * PIXEL
model.tube("window_bar", "grey", [drum + pane + UP * h for h in (0.52, 0.78)], 0.055, 8)

tail, tip = at(948, 1201, DECK + 0.06), at(868, 1053, DECK + 0.09)
across = unit(np.cross(tip - tail, UP))
model.loft("board", "team", *[[p + across * s * w + UP * d for s, d in ((1, 0.022), (1, -0.022), (-1, -0.022), (-1, 0.022))]
                              for p, w in ((tail, 0.07), (tip, 0.075))])
model.loft("board_mount", "dark", *[[tail + across * s * 0.09 + unit(tip - tail) * t + UP * d for s, t in
                                     ((1, -0.05), (1, 0.12), (-1, 0.12), (-1, -0.05))] for d in (-0.05, -0.02)])

# Stairs: two brass-topped rails with treads between, down to a small landing.
high, low = np.array([at(1006, 1250, DECK), at(1030, 1226, DECK)]), np.array([at(1200, 1452, 0.12), at(1222, 1416, 0.12)])
for a, b, wide in zip(high, low, (0.034, 0.030)):
    slope = [a, a + (b - a) * 0.08 + UP * 0.02, *(a + (b - a) * t for t in np.linspace(0.2, 1, 6))]
    model.tube("stair_rail", "brass", slope, wide, 8)
    outward = np.array([0, 0, 0.018])
    model.loft("stair_side", "white", [a + outward, a - outward, b - outward, b + outward],
               [p - UP * d for p, d in ((a + outward, 0.17), (a - outward, 0.17), (b - outward, 0.12), (b + outward, 0.12))])
for t in np.linspace(0.06, 0.96, 15):
    a, b = (h + (g - h) * t - UP * 0.06 for h, g in zip(high, low))
    model.loft("tread", "grey", *[[p + [x, y, 0] for p, y in ((a, 0), (b, 0), (b, -0.025), (a, -0.025))]
                                  for x in (-0.03, 0.035)])
block("landing", "white", [(1196, 1444), (1222, 1412), (1262, 1418), (1240, 1468)], 0, 0.10)
rod("brass", [(1200, 1452, 0.12), (1232, 1462, 0.12), (1246, 1440, 0.12), (1262, 1418, 0.12), (1222, 1414, 0.12)], 0.03)
block("landing_step", "grey", [(1238, 1464), (1258, 1428), (1308, 1450), (1282, 1478)], 0, 0.05)
for t in (0.35, 0.7):  # struts under the stairs
    a = high.mean(0) + (low.mean(0) - high.mean(0)) * t
    model.tube("stair_strut", "grey", [a - UP * 0.1, a * FLAT], 0.03, 8)

# --- the machine at the right: a box with brass edges and levers on top -------------------------
BOX = 0.80
CORNERS = [(1110, 534), (1224, 508), (1328, 645), (1184, 652)]
box = block("machine", "white", CORNERS, 0, BOX)
for i, j in ((0, 1), (1, 2), (2, 3), (3, 0)):
    model.tube("machine_edge", "brass", [box[i], box[j]], 0.028, 8)
for p in box:
    model.tube("machine_edge", "brass", [p, p * FLAT], 0.030, 8)
middle = sum(box) / 4
for i, j in ((3, 2), (0, 3)):  # sunk plates in the front and pool sides
    a, b = box[i], box[j]
    outward = unit((a + b) / 2 * FLAT - middle * FLAT) * 0.008
    plate = [a + (b - a) * t + UP * (h - BOX) + outward for t, h in ((0.12, 0.08), (0.88, 0.08), (0.88, 0.70), (0.12, 0.70))]
    model.loft("machine_plate", "grey", [p - outward * 2 for p in plate], plate)
block("machine_well", "dark", [(1180, 602), (1262, 594), (1282, 610), (1196, 618)], BOX, BOX + 0.008)
block("machine_well", "grey", [(1152, 560), (1200, 552), (1212, 566), (1165, 575)], BOX, BOX + 0.008)
for foot, top in (((1167, 566), 0.98), ((1194, 604), 1.02), ((1228, 606), 1.14), ((1262, 602), 1.10)):
    base = at(*foot, BOX)
    model.tube("machine_post", "grey", [base, base + UP * (top - BOX)], 0.028, 8)
rod("brass", [(1183, 560, 1.05), (1228, 540, 1.13), (1270, 522, 1.2)], 0.038)
model.ellipsoid("machine_knob", "brass", at(1228, 600, BOX + 0.04), 0.045, 8)
rod("brass", [(1158, 498, BOX + 0.02), (1195, 506, BOX + 0.09), (1230, 528, BOX + 0.06), (1246, 545, BOX)], 0.04)
block("machine_seat", "white", [(1232, 545), (1262, 540), (1276, 560), (1244, 566)], BOX, BOX + 0.10)
for x, y in ((1308, 608), (1327, 634)):  # brass hoops over the right-hand edge
    hoop = [at(x, y, 0.76) + [0.075 * np.cos(a), 0.17 * np.sin(a), 0.03 * np.cos(a)]
            for a in np.linspace(-0.4, np.pi + 0.4, 14)]
    model.tube("machine_hoop", "brass", hoop, 0.03, 8)
rod("brass", [(1322, 655, 0.7), (1328, 690, 0.45), (1325, 745, 0.05)], 0.035)
rod("brass", [(1186, 655, 0.76), (1190, 700, 0.42), (1196, 752, 0.04)], 0.045)

# --- the spiral slide round its tower -----------------------------------------------------------
PEAK = 2.05  # height of the platform
heart, crown = at(1112, 354), at(1094, 105, PEAK)
SHAPE = [  # (radius in pixels, height)
    (114, 0), (115, 0.06), (106, 0.22), (88, 0.42), (70, 0.60), (60, 0.72), (56, 0.92), (57, 1.12),
        (62, 1.35), (60, 1.6),
    (56, 1.85), (56, PEAK)]


def core(height):
    """The tower's axis at a height."""
    return heart + (crown - heart) * [1, 0, 1] * height / PEAK + UP * height


shape = spline(SHAPE, 4, closed=False)
rings = [core(h) + disc(r * PIXEL) for r, h in shape]
rings = [core(0) + disc(1e-4), *rings, core(PEAK) + disc(1e-4)]
model.solid("slide_tower", "white", np.concatenate(rings), ring_faces(len(rings), 32))
model.solid("slide_deck", "grey", np.concatenate([core(PEAK) + disc(0.19, 0), core(PEAK) + disc(0.185, 0.02),
                                                  core(PEAK) + disc(1e-4, 0.022)]), ring_faces(3, 32))
for height, radius, thick in ((PEAK, 57, 0.032), (0.74, 61, 0.034)):
    model.tube("slide_ring", "brass", core(height) + disc(radius * PIXEL), thick, 10, closed=True)
for turn in (0.35, 1.05, 2.5, 3.6, 4.7, 5.6):  # brass ribs down the skirt
    rib = [core(h) + np.array([np.cos(turn), 0, np.sin(turn)]) * r * PIXEL for r, h in shape[2:22]]
    model.tube("slide_rib", "brass", rib, 0.030, 8, flatten=[np.cos(turn), 0.5, np.sin(turn)])
sheet("slide_door", "brass", [[core(h) + np.array([np.cos(a), 0, np.sin(a)])
                               * (np.interp(h, shape[:, 1], shape[:, 0]) * PIXEL + 0.012)
                               for a in np.linspace(0.75, 1.45, 8)] for h in (1.18, 1.08, 0.98, 0.88)])
TURNS = [  # (degrees from the right toward the viewer, height, distance from the axis in pixels)
    (-60, 2.10, 34), (-25, 2.10, 54), (15, 2.00, 64), (50, 1.88, 68), (90, 1.73, 72), (130, 1.61, 74),
        (175, 1.53, 72),
    (225, 1.47, 74), (270, 1.42, 78), (320, 1.38, 82), (360, 1.30, 84), (385, 1.14, 88), (415, 1.03, 90),
        (445, 0.95, 88)]
coil = [core(h) + np.array([np.cos(np.radians(a)), 0, np.sin(np.radians(a))]) * r * PIXEL for a, h, r in TURNS]
coil = spline([*coil, at(1062, 343, 0.78), at(1030, 360, 0.67), at(1005, 377, 0.58)], 9, closed=False)
walked = np.r_[0, np.cumsum(np.linalg.norm(np.diff(coil, axis=0), axis=1))]
tube("white", "slide", coil, np.interp(walked / walked[-1], (0, 0.15, 0.4, 1), (0.105, 0.115, 0.125, 0.11)), 18)
for i, half in ((14, 0.02), (28, 0.02), (40, 0.022), (49, 0.03), (91, 0.03), (103, 0.028), (121, 0.045)):
    way = unit(coil[i + 1] - coil[i - 1])
    model.tube("slide_collar", "brass", [coil[i] - way * half, coil[i] + way * half], 0.138, 20)
way = unit(np.array([-0.55, 0.12, 0.8]))  # the slide's flared mouth over the pool
mouth = at(982, 392, 0.48)
rise = 0.52 * np.array([1, 0, 0]) - 0.85 * DOWN  # leans to the right on screen
rise = unit(rise - way * (rise @ way))
for name, material, scale, start, stop in (
        ("slide_mouth", "brass", 1.0, -0.06, 0.03), ("slide_mouth_inside", "brass_dark", 0.72, 0.0, 0.036)):
    oval = 0.235 * np.cos(CIRCLE)[:, None] * rise + 0.125 * np.sin(CIRCLE)[:, None] * np.cross(way, rise)
    oval = [mouth + scale * oval + way * s for s in (start, stop)]
    model.loft(name, material, *oval)
for x, y, tall in ((1047, 88, 0.30), (1073, 78, 0.34)):  # the ladder's grab handles
    foot = at(x, y, PEAK)
    hoop = [foot + [s * 0.052, h * tall, 0] for s, h in ((-1, 0), (-1, 0.75), (-0.6, 0.97), (0.6, 0.97),
        (1, 0.75), (1, 0))]
    model.tube("slide_handle", "brass", hoop, 0.026, 8)
model.tube("slide_spout", "white", [core(1.62) + [-0.2, 0, 0], at(1010, 156, 1.62), at(992, 168, 1.60)],
           [0.09, 0.07, 0.01], 8)

# --- water, foam at the inlets, and the team-colour streams running over it ---------------------


def surface(centre, points):
    """Water inside an outline of pixels, all of it in sight of `centre`."""
    outline, middle = np.array([at(x, y, WATER) for x, y in points]), at(*centre, WATER)
    n, inner = len(outline), middle + (outline - middle) * 0.55
    vertices = np.vstack([inner, outline, middle])
    faces = np.array(ring_faces(2, n) + [(2 * n, i, (i + 1) % n) for i in range(n)])
    a, b, c = np.moveaxis(vertices[faces], 1, 0)
    faces = np.where((np.cross(b - a, c - a)[:, 1] > 0)[:, None], faces, faces[:, ::-1])
    model.add("water", "water", vertices, faces[:2 * n])
    model.add("water", "water_deep", vertices, faces[2 * n:])


surface((720, 780), [(395, 490), (490, 415), (600, 382), (705, 370), (840, 376), (960, 405), (1080, 460),
        (1150, 540), (1200, 660),
                     (1255, 740), (1262, 900), (1240, 990), (1130, 1130), (960, 1215), (720, 1240),
        (540, 1230), (450, 1170),
                     (380, 1100), (283, 1020), (240, 900), (228, 780), (250, 670), (300, 590), (340, 540)])
surface((245, 450), [(410, 420), (398, 378), (335, 342), (240, 338), (150, 368), (95, 422), (78, 480),
        (98, 535), (140, 565), (290, 580),
                     (400, 580), (420, 480)])
surface((290, 1180), [(170, 1055), (280, 1025), (400, 1060), (450, 1180), (440, 1290), (400, 1380),
        (300, 1345), (220, 1335), (155, 1295),
                      (108, 1235), (92, 1165), (112, 1100)])
surface((415, 1420), [(300, 1330), (440, 1300), (530, 1350), (562, 1395), (562, 1440), (532, 1488),
        (480, 1522), (410, 1532), (350, 1525),
                      (303, 1490), (280, 1440), (280, 1380)])
surface((1290, 1100), [(1130, 1110), (1230, 990), (1310, 978), (1385, 995), (1440, 1042), (1460, 1110),
        (1448, 1178), (1392, 1230),
                       (1310, 1248), (1228, 1230), (1168, 1185)])
rng = np.random.default_rng(9)
for x, y, spread, count in ((370, 545, 32, 24), (345, 1085, 34, 26), (370, 1335, 30, 20), (1225, 1070, 26, 18)):
    for _ in range(count):
        a, b = rng.normal((x, y), spread)
        size = rng.uniform(0.015, 0.045)
        model.ellipsoid("foam", "foam", at(a, b, WATER), (size * 1.3, 0.010, size), 4)


def stream(points):
    """A streak on the water along (x, y, half width in pixels, height over the water)."""
    path = spline(points, 7, closed=False)
    middle = np.array([at(x, y, WATER + 0.012 + max(h, 0)) for x, y, _, h in path])
    side = np.cross(UP, unit(np.gradient(middle * FLAT, axis=0))) * (path[:, 2] * PIXEL)[:, None]
    sheet("stream", "team", np.stack([middle + side, middle + UP * 0.006, middle - side], 1))


stream([(262, 460, 11, 0), (280, 440, 11, 0), (262, 425, 11, 0), (228, 436, 11, 0), (212, 465, 12, 0),
        (260, 484, 12, 0),
        (325, 498, 12, 0), (365, 535, 12, 0), (385, 595, 12, 0), (455, 638, 12, 0), (478, 695, 12, 0),
        (510, 730, 9, 0),
        (545, 723, 4, 0), (603, 764, 4, 0), (636, 762, 4, 0)])
stream([(1138, 655, 28, 0.02), (1095, 665, 22, 0), (1055, 690, 14, 0), (985, 700, 12, 0), (935, 750, 12, 0),
        (890, 798, 12, 0),
        (825, 802, 9, 0), (782, 792, 4, 0), (756, 819, 4, 0), (727, 820, 4, 0)])
stream([(1206, 825, 20, 0), (1160, 845, 13, 0), (1118, 808, 12, 0), (1062, 810, 12, 0), (1012, 858, 12, 0),
        (945, 864, 10, 0),
        (905, 856, 4, 0), (882, 877, 4, 0), (852, 877, 4, 0)])
stream([(1290, 1096, 9, 0), (1335, 1084, 11, 0), (1335, 1130, 12, 0), (1290, 1148, 12, 0),
        (1245, 1130, 12, 0), (1220, 1080, 12, 0),
        (1175, 1060, 12, 0), (1140, 1018, 12, 0), (1055, 1012, 12, 0), (1020, 945, 12, 0),
        (900, 932, 10, 0), (870, 930, 5, 0),
        (820, 950, 4, 0), (800, 936, 4, 0)])

for pieces in model.parts.values():  # nothing reaches below the ground
    for triangles, _ in pieces:
        triangles[..., 1] = np.maximum(triangles[..., 1], 0)
model.save(HERE / "pool2b0.glb")
