#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Inn level 1 (inn0b0), modelled by hand from its HD sprite.

A hollow ring of rough logs lying on the ground, with a gate at the front, an oven and
its horn-shaped chimney at the back right, and two tables with stools on the open floor.

`at(x, y, height)` takes a pixel of the 256 px HD sprite enlarged to 1024 px, and a
height in map tiles, so a part moves by pointing at a new place in the art. The back
is invented: the sprite does not show it. README.md beside this file has the steps.

    python content-src/gfx/authored/buildings/inn0b0.py    # rewrites inn0b0.glb
"""
import sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[3] / "tools/artwork"))
from building_mesh import Model, SpriteView, ring_faces, spline, unit  # noqa: E402

PIXELS = 512  # enlarged sprite pixels in a tile
at = SpriteView(1024, tiles=2)
model = Model("inn_level_1", {
    "wood_pale": ((222, 188, 128), 0.7),
    "wood_light": ((182, 137, 74), 0.75),
    "wood_mid": ((142, 99, 48), 0.85),
    "wood_dark": ((84, 50, 24), 0.9),
    "crack": ((58, 32, 16), 0.95),
    "soot": ((20, 12, 8), 1.0),
    "fire": ((236, 62, 22), 0.4),
    "ember": ((250, 170, 40), 0.4),
    "metal": ((120, 120, 124), 0.6),
    "team": ((60, 205, 85), 0.35),
})
UP = np.array([0.0, 1, 0])
SIDES = 40  # points around a log


# --- logs: round bars of varying thickness with an uneven, painted surface ------------------
def skin(name, rings, paint):
    """Rings of equally many points, joined; `paint(j, i)` names each patch's material."""
    around = len(rings[0])
    vertices, faces = np.concatenate(rings), np.array(ring_faces(len(rings), around))
    a, b, c = np.moveaxis(vertices[faces], 1, 0)
    middle = np.repeat([ring.mean(0) for ring in rings[:-1]], 2 * around, axis=0)
    if (np.cross(b - a, c - a) * (a - middle)).sum() < 0:
        faces = faces[:, ::-1]
    patch = np.array([paint(j, i) for j in range(len(rings) - 1) for i in range(around)])
    for material in dict.fromkeys(patch):
        model.add(name, material, vertices, faces[np.repeat(patch == material, 2)])


def grain(angle, s, phase, top=np.pi / 2):
    """Angles round a bar, shifted along its length so that the painted bands wander and swell."""
    swell = 0.24 * np.sin(8 * s + phase[3]) + 0.14 * np.sin(19 * s + phase[4])
    return angle + swell * np.sin(2 * (angle - top)) + 0.10 * np.sin(13 * s + phase[5])


def shade(facing):
    return "wood_pale" if facing > 0.93 else "wood_light" if facing > 0.2 else "wood_mid" if facing > -0.4 else "wood_dark"


class Log:
    """A bar through (x, y, half-width[, height]) sprite points; without a height it lies on the ground."""

    def __init__(self, points, steps=10, closed=False):
        rows = []
        for x, y, half, *height in points:
            radius = half / PIXELS
            rows.append([*at(x, y, height[0] if height else radius * 0.97), radius])
        rows = np.array(spline(rows, steps, closed))
        self.path, self.radius = rows[:, :3], rows[:, 3]
        self.along = unit(np.gradient(self.path, axis=0))
        self.side = unit(np.cross(self.along, UP + abs(self.along[:, [1]]) * [0.0, 0, 1]))
        self.top = np.cross(self.side, self.along)

    def point(self, where, angle, swell=1.0):
        """Surface point at a fraction of the length; angle 0 is the right side, pi / 2 the top."""
        j = np.asarray(where) * (len(self.path) - 1)
        mix = [np.stack([np.interp(j, np.arange(len(v)), v[:, k]) for k in range(3)], -1)
               for v in (self.path, self.side, self.top)]
        radius = np.interp(j, np.arange(len(self.path)), self.radius)[..., None] * np.asarray(swell)[..., None]
        angle = np.asarray(angle)[..., None]
        return mix[0] + radius * (np.cos(angle) * mix[1] + np.sin(angle) * mix[2])

    def draw(self, name, seed, rough=0.025, ends=True):
        rng = np.random.default_rng(seed)
        count = len(self.path)
        angle = np.linspace(0, 2 * np.pi, SIDES, endpoint=False)
        phase = rng.uniform(0, 2 * np.pi, 6)
        where = np.linspace(0, 1, count)
        walk = np.r_[0, np.cumsum(np.linalg.norm(np.diff(self.path, axis=0), axis=1))]
        rings = []
        for j in range(count):
            swell = 1 + rough * (np.sin(3 * angle + 5 * walk[j] + phase[0])
                                 + 0.6 * np.sin(7 * angle - 9 * walk[j] + phase[1])
                                 + 0.8 * np.sin(14 * walk[j] + phase[2]))
            rings.append(self.point(np.full(SIDES, where[j]), grain(angle, walk[j], phase), swell))
        if ends:
            for ring, j in ((rings[0], 0), (rings[-1], -1)):
                rounded = [self.path[j] + (ring - self.path[j]) * s + self.along[j] * self.radius[j] * d * (1 if j else -1)
                           for s, d in ((0.93, 0.10), (0.72, 0.2), (0, 0.24))]
                rings = rings + rounded if j else rounded[::-1] + rings
        skin(name, rings, lambda j, i: shade(np.sin(angle[i] + np.pi / SIDES)))

    def crack(self, where, lean=0.0, start=-0.5, end=3.6, width=0.013, wobble=0.012, seed=0):
        """A dark split round the log, sloping by `lean` of its length."""
        angle = np.linspace(start, end, 30)
        phase = seed * 1.7 + where * 40
        track = where + lean * (angle - np.pi / 2) + wobble * np.sin(3 * angle + phase)
        path = self.point(np.clip(track, 0, 1), angle, 1.01)
        thick = width * np.sin(np.linspace(0.25, np.pi - 0.25, 30))
        model.tube("crack", "crack", path, thick, 6)

    def groove(self, start, end, angle, bend=0.0, width=0.007):
        """A dark line along the grain."""
        t = np.linspace(0, 1, 16)
        path = self.point(start + (end - start) * t, angle + bend * np.sin(np.pi * t), 1.012)
        model.tube("crack", "crack", path, width * np.sin(np.linspace(0.2, np.pi - 0.2, 16)), 5)


# --- the ring ------------------------------------------------------------------------------
left = Log([(720, 345, 80), (640, 296, 76), (540, 279, 72), (430, 284, 71), (305, 331, 70), (188, 415, 77), (129, 535, 87),
            (139, 655, 91), (218, 755, 98), (318, 822, 90)])
left.draw("left_log", 1)
for where, lean, seed in ((0.16, 0.02, 1), (0.255, -0.02, 2), (0.30, -0.02, 3), (0.345, -0.015, 4), (0.44, 0.02, 5),
                          (0.70, 0.0, 6), (0.89, 0.015, 7)):
    left.crack(where, lean, seed=seed)
for start, end, angle, bend in ((0.18, 0.24, 1.9, 0.3), (0.46, 0.52, 2.2, -0.2), (0.53, 0.60, 1.1, 0.3),
                                (0.55, 0.66, 2.4, 0.2),
                                (0.72, 0.80, 2.2, 0.3), (0.91, 0.97, 2.0, 0.1), (0.91, 0.98, 1.6, 0.2),
                                (0.36, 0.43, 1.2, 0.3),
                                (0.62, 0.68, 0.6, -0.2), (0.76, 0.84, 1.2, 0.2), (0.48, 0.54, 0.6, 0.2),
                                (0.20, 0.26, 1.2, 0.3), (0.67, 0.74, 2.9, 0.2), (0.80, 0.88, 2.8, -0.2)):
    left.groove(start, end, angle, bend)

right = Log([(800, 330, 50), (852, 385, 92), (872, 465, 90), (879, 560, 85), (866, 660, 95), (818, 762, 112),
             (752, 846, 92), (705, 905, 68), (675, 945, 42)])
right.draw("right_log", 2)
for where, lean, start, end, seed in ((0.22, 0.02, -0.4, 1.4, 1), (0.31, -0.01, -0.5, 1.2, 2), (0.50, 0.02, -0.5, 1.3, 3),
                                      (0.60, 0.02, 1.9, 3.5, 4)):
    right.crack(where, lean, start, end, seed=seed)
for k in range(7):
    right.groove(0.55 + 0.015 * k, 0.78 - 0.01 * k, 0.15 + 0.22 * k, 0.12)
right.groove(0.26, 0.48, 2.5, 0.2)
for start, end, angle in ((0.10, 0.17, 0.3), (0.12, 0.20, 0.7), (0.24, 0.30, 0.1), (0.33, 0.40, 0.4), (0.45, 0.52, 0.0),
                          (0.54, 0.62, 2.4), (0.60, 0.68, -0.2), (0.80, 0.92, 0.6), (0.82, 0.95, 1.0), (0.04, 0.10, 1.8)):
    right.groove(start, end, angle, 0.25, 0.010)

# --- the gate: an arch over the way in, on two flared feet ------------------------------------
GATE = 0.36  # height of the arch's middle
arch = Log([(432, 962, 18), (398, 956, 40), (356, 912, 58, 0.15), (368, 850, 58, 0.25), (425, 798, 54, 0.32),
            (500, 765, 54, GATE),
            (580, 756, 50, GATE), (660, 775, 54, 0.30), (735, 800, 66, 0.22)])
arch.draw("gate_arch", 3)
arch.crack(0.27, 0.0, 0.3, 3.4, seed=1)
arch.crack(0.70, 0.01, 0.0, 3.4, seed=2)
arch.groove(0.12, 0.34, 1.9, 0.4)
arch.groove(0.32, 0.62, 0.7, 0.2)
leg = Log([(690, 790, 62, 0.28), (680, 850, 58, 0.2), (666, 915, 50, 0.11), (640, 958, 38), (598, 962, 16)])
leg.draw("gate_leg", 5)
leg.groove(0.05, 0.6, 0.6, 0.2)

# --- broken branch stubs on the outside, right --------------------------------------------------
for x, y, dx, dy, half in ((918, 598, 30, -4, 20), (920, 505, 20, -14, 15), (916, 706, 26, 14, 17), (900, 318, 22, -4, 22)):
    stub = Log([(x - 30, y, half, 0.17), (x, y, half, 0.16), (x + dx, y + dy, half * 0.85, 0.14)], 5)
    stub.draw("stub", 6, 0.02)
    model.ellipsoid("stub_end", "crack", stub.path[-1] + stub.along[-1] * half * 0.2 / PIXELS, half * 0.62 / PIXELS, 6)

# --- chimney horn over the oven -------------------------------------------------------------------
HORN = 1.22  # height of the chimney's top
turn = np.linspace(0, 2 * np.pi, SIDES, endpoint=False)
#        height, x, ground y, half-width
HORN_RINGS = [(0.0, 806, 384, 138), (0.10, 806, 384, 140), (0.20, 802, 384, 128), (0.30, 796, 384, 110),
              (0.42, 788, 384, 86),
              (0.55, 780, 383, 66), (0.68, 775, 382, 51), (0.82, 774, 382, 45), (0.98, 775, 382, 43), (1.12, 775, 382, 40),
              (1.17, 775, 382, 42), (HORN, 775, 382, 41), (1.225, 775, 382, 37)]


LIT = np.pi * 0.56  # the horn is painted palest down the front, to the left of the middle


def horn_ring(row, swell=1.0):
    height, x, y, half = row
    around = grain(turn, height, (0, 0, 0, 1, 2, 3), LIT) if height < 1.1 else turn
    wave = 1 + (0.03 * np.sin(3 * around + 6 * height) + 0.02 * np.sin(8 * around - 5 * height)) * (height < 1.1)
    spokes = np.stack([np.cos(around), 0 * turn, np.sin(around)], 1)
    return at(x, y) + UP * height + (half / PIXELS * swell * wave)[:, None] * spokes


rows = spline(HORN_RINGS, 4, closed=False)
skin("horn", [horn_ring(row) for row in rows], lambda j, i: shade(max(np.cos(turn[i] + np.pi / SIDES - LIT), -0.3)))
flue = [horn_ring((h, 775, 382, half)) for h, half in ((0.90, 0.01), (0.90, 27), (1.10, 31), (1.225, 37))]
model.add("horn_flue", "soot", np.concatenate(flue), np.array(ring_faces(len(flue), SIDES))[:, ::-1])
lip = horn_ring((1.13, 775, 382, 42))
model.tube("horn_band", "crack", lip, 0.007, 6, closed=True)
for start, end, twist in ((2.6, 1.9, 8), (1.15, 0.35, 3), (0.5, -0.1, 5), (3.6, 4.3, 2)):  # splits down the horn's flare
    line = []
    for k, t in enumerate(np.linspace(0, 1, 22)):
        ring = horn_ring(rows[int(8 + t * 20)][...], 1.008)
        a = (start + (end - start) * (1 - t) + 0.06 * np.sin(twist * t)) % (2 * np.pi)
        line.append(ring[int(round(a / (2 * np.pi) * SIDES)) % SIDES] if k % 3 == 0 else [np.nan] * 3)
    line = np.array([p for p in line if not np.isnan(p[0])])
    line = spline(line, 5, closed=False)
    model.tube("crack", "crack", line, 0.009 * np.sin(np.linspace(0.2, np.pi - 0.2, len(line))), 6)

# --- oven mouth, facing the tables ------------------------------------------------------------------
mouth = at(653, 432, 0.155)
back = at(775, 345, 0.18)
face = unit(np.array([-0.62, 0.30, 0.74]))  # the way it opens
wide = unit(np.cross(UP, face))
tall = np.cross(face, wide)


def mouth_ring(centre, across, high):
    wave = 1 + 0.025 * np.sin(5 * turn + 1)
    ring = centre + (np.cos(turn) * across * wave)[:, None] * wide + (np.sin(turn) * high * wave)[:, None] * tall
    ring[:, 1] = np.maximum(ring[:, 1], 0)
    return ring


hood = [mouth_ring(back, 0.21, 0.22), mouth_ring(back * 0.5 + mouth * 0.5, 0.19, 0.20),
        mouth_ring(mouth - face * 0.05, 0.165, 0.172),
        mouth_ring(mouth, 0.155, 0.16), mouth_ring(mouth + face * 0.012, 0.135, 0.14), mouth_ring(mouth, 0.118, 0.122)]
skin("oven_hood", hood,
     lambda j, i: "wood_light" if np.sin(turn[i]) > 0.1 and j < 3 else "wood_mid" if j < 4 else "wood_dark")
inside = [mouth_ring(mouth, 0.118, 0.122), mouth_ring(mouth - face * 0.05, 0.11, 0.115),
          mouth_ring(mouth - face * 0.055, 0.001, 0.001)]
vertices, faces = np.concatenate(inside), np.array(ring_faces(3, SIDES))
a, b, c = np.moveaxis(vertices[faces], 1, 0)
if (np.cross(b - a, c - a) @ face).sum() < 0:
    faces = faces[:, ::-1]
model.add("oven_inside", "soot", vertices, faces)
model.tube("oven_rim", "crack", mouth_ring(mouth - face * 0.045, 0.171, 0.178), 0.008, 6, closed=True)
hearth = mouth - face * 0.05 - tall * 0.075
for side, height, lean, material in ((-0.03, 0.13, 0.02, "fire"), (0.02, 0.09, 0.03, "fire"), (0.055, 0.06, -0.01, "ember")):
    flame = [hearth + wide * (side + lean * t) + tall * height * t + face * 0.03 for t in np.linspace(0, 1, 6)]
    model.tube("flame", material, flame, [0.02, 0.028, 0.024, 0.016, 0.008, 0.001], 8)

# --- tables and stools ----------------------------------------------------------------------------------
TABLE = 0.12  # height of the table tops
for start, end, half, stools in (((463, 487), (548, 604), 0.046, ((424, 562), (453, 573), (476, 602), (495, 633),
                                                                  (525, 507), (548, 541), (569, 566), (586, 588))),
                                 ((284, 540), (356, 652), 0.036, ((292, 606), (311, 630), (328, 653),
                                                                  (351, 560), (367, 579), (383, 598), (399, 622)))):
    start, end = at(*start, TABLE), at(*end, TABLE)
    run = unit(end - start)
    aside = np.cross(run, UP)

    def slab(low, high, across, spare=0.0):
        return [[p + aside * s * across + UP * h for p, s in ((start - run * spare, -1), (end + run * spare, -1),
                                                              (end + run * spare, 1), (start - run * spare, 1))]
                for h in (low, high)]

    model.loft("table_frame", "metal", *slab(-0.028, -0.012, half * 1.25, 0.012))
    for shift in (-0.5, 0.5):  # two planks
        plank = [[p + aside * shift * half * 1.04 for p in outline] for outline in slab(-0.012, 0.008, half * 0.48)]
        model.loft("table_top", "team", *plank)
    for t in (0.15, 0.85):
        foot = start + (end - start) * t
        for s in (-1, 1):
            leg = [foot + aside * s * half * 0.7 - UP * 0.02, foot + aside * s * half - UP * TABLE]
            model.tube("table_leg", "metal", leg, 0.009, 6)
    for x, y in stools:
        seat = at(x, y, 0.06)
        model.lathe("stool", "metal", seat * [1, 0, 1], [(0, 0), (0.016, 0), (0.01, 0.045), (0, 0.045)], 10)
        model.lathe("stool_seat", "team", seat,
                    [(0, -0.018), (0.022, -0.018), (0.027, -0.006), (0.022, 0.008), (0, 0.011)], 14)

model.save(HERE / "inn0b0.glb")
