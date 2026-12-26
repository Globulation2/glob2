#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Inn level 1 (inn0b0), modelled by hand from its HD sprite.

A mud hut: a rounded wall round an open floor, with an arched doorway at the front, an oven
under its horn-shaped chimney at the back right, and two tables with stools. The walls, arch
and chimney are one surface, run together like wet mud from the bars listed below.

`at(x, y, height)` takes a pixel of the 256 px HD sprite enlarged to 1024 px, and a
height in map tiles, so a part moves by pointing at a new place in the art. The back
is invented: the sprite does not show it. README.md beside this file has the steps.

    python content-src/gfx/authored/buildings/inn0b0.py    # rewrites inn0b0.glb
"""
import sys
from pathlib import Path

import numpy as np
from scipy.spatial import cKDTree

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[3] / "tools/artwork"))
from building_mesh import Model, SpriteView, ring_faces, spline, surface, unit, vertex_normals  # noqa: E402

PIXELS = 512  # enlarged sprite pixels in a tile
at = SpriteView(1024, tiles=2)
model = Model("inn_level_1", {
    "mud_pale": ((222, 188, 128), 0.7),
    "mud_light": ((182, 137, 74), 0.75),
    "mud_mid": ((142, 99, 48), 0.85),
    "mud_dark": ((84, 50, 24), 0.9),
    "crack": ((92, 54, 26), 0.95),
    "soot": ((20, 12, 8), 1.0),
    "fire": ((236, 62, 22), 0.4),
    "ember": ((250, 170, 40), 0.4),
    "metal": ((120, 120, 124), 0.6),
    "team": ((60, 205, 85), 0.35),
})
UP = np.array([0.0, 1, 0])
SIDES = 40  # points around a round part


# --- mud: bars of varying thickness, run together ---------------------------------------------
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


def bar(points):
    """A bar through (x, y, half-width[, height]) sprite points, as [position, radius] rows;
    without a height it lies on the ground."""
    rows = [[*at(x, y, height[0] if height else half / PIXELS * 0.97), half / PIXELS] for x, y, half, *height in points]
    return np.array(spline(rows, 16, closed=False))


# --- walls and doorway --------------------------------------------------------------------------
GATE = 0.60  # height of the arch's middle line; it stands upright on its feet
BARS = [
    # the wall from behind the oven round the left to the doorway, then the right-hand wall
    bar([(720, 345, 80), (640, 296, 76), (540, 279, 72), (430, 284, 71), (305, 331, 70), (188, 415, 77), (129, 535, 87),
         (139, 655, 91), (218, 755, 98), (318, 832, 88), (372, 895, 62)]),
    bar([(800, 330, 50), (852, 385, 92), (872, 465, 90), (879, 560, 85), (866, 660, 95), (818, 762, 112),
         (752, 846, 92), (705, 905, 68), (675, 945, 42)]),
    # the arch, foot to foot
    bar([(432, 962, 18), (398, 956, 40), (362, 912, 58, 0.14), (372, 850, 58, GATE * 0.58),
         (425, 795, 55, GATE * 0.85), (500, 765, 54, GATE * 0.98), (575, 758, 53, GATE), (640, 772, 54, GATE * 0.92),
         (682, 812, 56, GATE * 0.72), (692, 865, 58, GATE * 0.42), (672, 918, 50, 0.1), (640, 958, 38), (598, 962, 16)]),
    # the wall climbing to the arch on either side
    bar([(665, 790, 48, GATE * 0.80), (725, 790, 62, GATE * 0.62), (800, 772, 84, 0.24)]),
    bar([(400, 825, 40, GATE * 0.72), (340, 835, 62, GATE * 0.42), (280, 800, 80, 0.17)]),
]

# --- ends of sticks poking out of the mud, right --------------------------------------------------
for x, y, dx, dy, half in ((918, 598, 30, -4, 20), (920, 505, 20, -14, 15), (916, 706, 26, 14, 17), (900, 318, 22, -4, 22)):
    model.tube("stick", "mud_dark", [at(x - 30, y, 0.17), at(x, y, 0.16), at(x + dx, y + dy, 0.14)],
               [half / PIXELS, half / PIXELS, half * 0.8 / PIXELS], 8)

# --- chimney horn over the oven -------------------------------------------------------------------
HORN = 1.22  # height of the chimney's top
turn = np.linspace(0, 2 * np.pi, SIDES, endpoint=False)
#        height, x, ground y, half-width
HORN_RINGS = [(0.0, 806, 384, 138), (0.10, 806, 384, 140), (0.20, 802, 384, 128), (0.30, 796, 384, 110),
              (0.42, 788, 384, 86),
              (0.55, 780, 383, 66), (0.68, 775, 382, 51), (0.82, 774, 382, 45), (0.98, 775, 382, 43), (1.12, 775, 382, 40),
              (1.17, 775, 382, 42), (HORN, 775, 382, 41), (1.225, 775, 382, 37)]


def horn_ring(row):
    height, x, y, half = row
    return at(x, y) + UP * height + half / PIXELS * np.stack([np.cos(turn), 0 * turn, np.sin(turn)], 1)


NECK = 0.95  # the chimney is part of the mud up to here, and a hollow pipe above
rows = np.array(spline(HORN_RINGS, 4, closed=False))
pipe = [horn_ring(row) for row in rows if row[0] > NECK - 0.03]
skin("horn", pipe, lambda j, i: "mud_pale" if 0.48 < turn[i] / np.pi < 0.68 else
     "mud_light" if turn[i] < np.pi * 1.04 else "mud_mid")
flue = [horn_ring((h, 775, 382, half)) for h, half in ((0.90, 0.01), (0.90, 27), (1.10, 31), (1.225, 37))]
model.add("horn_flue", "soot", np.concatenate(flue), np.array(ring_faces(len(flue), SIDES))[:, ::-1])
model.tube("horn_band", "crack", horn_ring((1.13, 775, 382, 42)), 0.007, 6, closed=True)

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
     lambda j, i: "mud_light" if np.sin(turn[i]) > 0.1 and j < 3 else "mud_mid" if j < 4 else "mud_dark")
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

# --- the mud itself -----------------------------------------------------------------------------------
CREASES = [  # lines pressed into it, as drawn on the art
    [(425, 235), (455, 290), (490, 335)], [(465, 212), (500, 262), (535, 318)], [(545, 235), (518, 300), (560, 352)],
    [(250, 292), (285, 325), (300, 360)], [(55, 588), (120, 598), (205, 602)], [(170, 835), (195, 795), (228, 770)],
    [(280, 930), (312, 860), (335, 800), (362, 765)], [(368, 835), (380, 880), (395, 930)],
    [(572, 703), (608, 722), (602, 756), (560, 790)], [(585, 348), (640, 300), (715, 240)], [(830, 215), (860, 285), (915, 335)],
    [(690, 330), (735, 390), (760, 455)], [(735, 745), (775, 712), (790, 690)], [(905, 420), (930, 470)],
    [(868, 590), (905, 565), (950, 572)], [(760, 790), (830, 772), (890, 725)], [(775, 822), (835, 805), (880, 770)],
    [(105, 455), (130, 480)], [(130, 690), (160, 720)], [(465, 800), (420, 835), (400, 870)]]
lines = [cKDTree(part[:, :3]) for part in BARS]


def on_art(points):
    """Where points show on the art, in tiles."""
    return np.stack([points[..., 0], points[..., 2] * at.sin - points[..., 1] * np.sqrt(1 - at.sin ** 2)], -1)


def blend(a, b, soft):
    return np.minimum(a, b) - np.maximum(soft - abs(a - b), 0) ** 2 / (4 * soft)


def mud(x, y, z):
    """Distance outside the walls, arch, chimney and oven."""
    points = np.stack(np.broadcast_arrays(x, y, z), -1)
    out = None
    for part, line in zip(BARS, lines):
        distance, nearest = line.query(points)
        distance = distance - part[nearest, 3]
        out = distance if out is None else blend(out, distance, 0.08)
    height = np.clip(points[..., 1], 0, NECK)
    axis = [np.interp(height, rows[:, 0], at(784, 383)[k] + (rows[:, 1 + k // 2] - (784, 383)[k // 2]) / PIXELS)
            for k in (0, 2)]
    radius = np.interp(height, rows[:, 0], rows[:, 3]) / PIXELS
    horn = np.maximum((np.hypot(points[..., 0] - axis[0], points[..., 2] - axis[1]) - radius) * 0.85, points[..., 1] - NECK)
    out = blend(out, horn, 0.10)
    along = np.clip(((points - back) @ (throat - back)) / ((throat - back) @ (throat - back)), 0, 1)
    out = blend(out, np.linalg.norm(points - back - along[..., None] * (throat - back), axis=-1) - 0.155, 0.05)
    # hand-smoothed, not machined
    bumps = np.sin(9 * points[..., 0] + 5 * points[..., 1]) * np.sin(8 * points[..., 2] + 1) + 0.6 * np.sin(17 * points[..., 0] - 11 * points[..., 2])
    return out + 0.006 * bumps


throat = mouth - face * 0.24  # the mud stops short of the oven's inside
vertices, faces = surface(mud, (-1.05, -0.06, -1.05), (1.05, 1.0, 1.35), 0.0205)
vertices[:, 1] = np.maximum(vertices[:, 1], 0)
faces = faces[(vertices[faces][:, :, 1] > 0).any(1)]
creases = cKDTree(np.concatenate([on_art(np.array([at(*p) for p in spline(path, 40, closed=False)])) for path in CREASES]))
near = creases.query(on_art(vertices))[0]
normal = vertex_normals(vertices, faces)
near = np.where(normal @ [0, np.sqrt(1 - at.sin ** 2), at.sin] > -0.2, near, 1.0)  # not on the far side
lit = normal @ unit(np.array([-0.25, 0.92, 0.3])) + 0.03 * np.sin(11 * vertices[:, 0] + 7 * vertices[:, 2])
stripe = np.where(vertices[:, 1] > 0.42, normal @ unit(np.array([-0.22, 0.12, 0.97])), 0)  # down the chimney's front
stripe[vertices[:, 0] < at(690, 383)[0]] = 0
model.paint("mud", vertices, faces, [
    ("mud_dark", np.maximum(0.05 - vertices[:, 1], 0.008 - near)),
    ("mud_mid", np.maximum(np.maximum(0.12 - vertices[:, 1], 0.020 - near), 0.05 - lit)),
    ("mud_pale", np.maximum(lit - 0.93, stripe - 0.95))], "mud_light")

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
