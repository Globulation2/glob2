#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""School level 1 (school0b0), modelled by hand from its HD sprite.

`at(x, y, height)` takes a pixel of the 256 px HD sprite enlarged to 1024 px, and a
height in map tiles, so a part moves by pointing at a new place in the art. The clay
ring is one surface: a rounded loaf over a traced outline, open at the front, where an
arch (ARCH) stands over the doorway, with lumps added and creases pressed in. The back is invented. README.md beside this file has the steps.

    python content-src/gfx/authored/buildings/school0b0.py    # rewrites school0b0.glb
"""
import sys
from pathlib import Path

import numpy as np
from scipy.spatial import cKDTree

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[3] / "tools/artwork"))
from building_mesh import Model, SpriteView, spline, surface, unit  # noqa: E402

at = SpriteView(1024, tiles=2)
model = Model("school_level_1", {
    "clay": ((160, 115, 52), 0.8),
    "clay_light": ((178, 135, 70), 0.75),
    "clay_pale": ((196, 158, 94), 0.7),
    "clay_brown": ((134, 88, 36), 0.85),
    "clay_dark": ((100, 58, 22), 0.9),
    "canvas": ((238, 238, 240), 0.6),
    "canvas_shade": ((206, 206, 210), 0.6),
    "strut": ((26, 26, 30), 0.6),
    "metal": ((120, 122, 128), 0.5),
})

# --- the ring's outline: (x, y, height of the edge seen there) -----------------------------
TOP = 0.30     # height of the ring
ROUND = 0.19   # radius of its shoulders
STEP = 0.0190  # size of the surface's cells
B = 0.155      # an edge seen from behind shows its shoulder, not its foot
OUTLINE = [  # from behind the tent round the left to the doorway, back along the yard, and on round the right
    (540, 215, B), (440, 212, B), (300, 197, B), (250, 215, B), (170, 310, B), (90, 400, B), (25, 490, 0.12),
    (10, 580, 0.08), (15, 690, 0.04), (50, 780, 0), (110, 855, 0), (200, 920, 0), (280, 965, 0), (360, 980, 0),
    (440, 960, 0), (488, 910, 0), (482, 850, 0), (440, 790, 0.05), (400, 700, B),
    (345, 650, B), (290, 630, 0.12), (275, 580, 0.08), (285, 520, 0.05), (330, 490, 0), (420, 430, 0), (480, 360, 0),
    (540, 340, 0), (600, 355, 0), (660, 390, 0), (740, 430, 0), (765, 480, 0.03), (757, 550, 0.08), (700, 610, B),
    (670, 690, B), (640, 780, 0.05), (598, 845, 0), (574, 905, 0), (585, 965, 0), (640, 988, 0), (735, 993, 0), (800, 935, 0), (900, 885, 0), (980, 810, 0),
    (1010, 740, 0), (1005, 650, 0.05), (982, 580, 0.08), (982, 490, 0.12), (960, 420, B), (900, 330, B),
    (850, 275, B), (760, 230, B), (650, 215, B)]
ARCH = [  # the doorway's arch, foot to foot: (x, y, height, radius) of its middle line
    (392, 905, 0.0, 0.19), (398, 845, 0.17, 0.185), (415, 780, 0.36, 0.175), (465, 720, 0.51, 0.17),
    (540, 700, 0.57, 0.17), (615, 722, 0.51, 0.17), (668, 785, 0.36, 0.175), (682, 850, 0.17, 0.185),
    (688, 910, 0.0, 0.19)]
LUMPS = [  # (x, y, half width, half length, turn in degrees, rise above the ring)
    (205, 490, 60, 80, 0, 0.045), (195, 655, 85, 115, 25, 0.06), (515, 690, 90, 70, 0, 0.05), (325, 840, 70, 105, 25, 0.05),
    (680, 920, 115, 55, 0, 0.03), (920, 705, 85, 85, 0, 0.09), (780, 660, 120, 100, -20, 0.045),
    (785, 315, 100, 75, 20, 0.05),
    (845, 520, 65, 45, 0, 0.03), (320, 330, 120, 85, -35, 0.035), (215, 310, 70, 45, -40, 0.03),
    (850, 830, 80, 45, -30, 0.02)]
CREASES = [  # paths pressed into the clay
    [(350, 210), (250, 235), (150, 340), (62, 450), (28, 560), (42, 700), (120, 810), (245, 900)],
    [(150, 362), (205, 385), (250, 440), (278, 510)], [(262, 250), (282, 295), (250, 335), (195, 375)],
    [(400, 255), (330, 270), (280, 310)], [(150, 380), (135, 440), (135, 520)],
    [(350, 650), (290, 710), (255, 775), (240, 880)],
    [(650, 650), (720, 730), (770, 810), (795, 885)], [(685, 300), (718, 398)], [(780, 412), (890, 352)],
    [(785, 470), (945, 418)], [(905, 440), (905, 560)], [(700, 630), (800, 562), (900, 570), (960, 605)],
    [(310, 780), (360, 840), (400, 905)], [(615, 690), (660, 770), (690, 860)], [(822, 735), (860, 790), (925, 840)],
    [(385, 690), (400, 760)], [(290, 420), (400, 330)]]


def depth_inside(outlines, x, z):
    """Distance inside the closed plan outlines (negative outside)."""
    inside, samples = np.zeros(x.shape, bool), []
    for outline in outlines:
        for p, q in zip(outline, np.roll(outline, -1, 0)):
            crosses = (p[1] > z) != (q[1] > z)
            with np.errstate(divide="ignore", invalid="ignore"):
                inside ^= crosses & (x < p[0] + (z - p[1]) * (q[0] - p[0]) / (q[1] - p[1]))
            samples.append(np.linspace(p, q, 6, endpoint=False))
    distance = cKDTree(np.concatenate(samples)).query(np.stack([x, z], -1))[0]
    return np.where(inside, distance, -distance)


def on_ring(path):
    """A path drawn on the art, laid on top of the ring, in plan."""
    return spline([at(x, y, TOP * 0.93) for x, y in path], 60, closed=False)[:, [0, 2]]


# --- clay ring -----------------------------------------------------------------------------
outlines = [spline([at(*p) for p in OUTLINE], 10)[:, [0, 2]]]
arch = spline([[*at(x, y, height), radius] for x, y, height, radius in ARCH], 40, closed=False)
arch_line = cKDTree(arch[:, :3])
creases = cKDTree(np.concatenate([on_ring(path) for path in CREASES]))


def lump(x, z):
    """Swelling of the ring's top in tiles, and how far inside a lump (0 edge, 1 middle)."""
    rise, within = np.zeros(x.shape), np.full(x.shape, -1.0)
    for px, py, wide, long, turn, height in LUMPS:
        middle, angle = at(px, py, TOP), np.radians(turn)
        u, v = x - middle[0], (z - middle[2]) * at.sin  # as drawn, so a round lump looks round
        u, v = u * np.cos(angle) - v * np.sin(angle), u * np.sin(angle) + v * np.cos(angle)
        inside = 1 - (u / (wide / 512)) ** 2 - (v / (long / 512)) ** 2
        rise = np.maximum(rise, height * np.clip(inside, 0, None) ** 0.6)
        within = np.maximum(within, inside)
    return rise, within


def over_door(x, y, z):
    """Distance outside the arch."""
    distance, nearest = arch_line.query(np.stack(np.broadcast_arrays(x, y, z), -1))
    return distance - arch[nearest, 3]


def clay(x, y, z):
    """Ring and arch, run together like wet clay."""
    a, b, soft = ring(x, y, z), over_door(x, y, z), 0.07
    return np.minimum(a, b) - np.maximum(soft - abs(a - b), 0) ** 2 / (4 * soft)


def ring(x, y, z):
    x, z = np.broadcast_arrays(x[:, 0], z[:, 0])
    depth = depth_inside(outlines, x, z)[:, None]
    press = 0.022 * np.exp(-(creases.query(np.stack([x, z], -1))[0] / 0.018) ** 2)
    top = (TOP + lump(x, z)[0] - press)[:, None]
    side, above = ROUND - depth, (y - top + ROUND)
    return np.hypot(np.maximum(side, 0), np.maximum(above, 0)) + np.minimum(np.maximum(side, above), 0) - ROUND


vertices, faces = surface(clay, (-1.1, -0.06, -1.1), (1.1, 0.84, 1.35), STEP)
vertices[:, 1] = np.maximum(vertices[:, 1], 0)
faces = faces[(vertices[faces][:, :, 1] > 0).any(1)]
plan = vertices[:, [0, 2]]  # marks lie where the art shows them, on the arch too
plan[:, 1] -= np.clip(vertices[:, 1] - TOP * 0.93, 0, None) * np.sqrt(1 - at.sin ** 2) / at.sin
within = lump(plan[:, 0], plan[:, 1])[1]
model.paint("ring", vertices, faces, [
    ("clay_dark", np.maximum(0.085 - vertices[:, 1], 0.0105 - creases.query(plan)[0])),
    ("clay_brown", np.maximum(0.16 - vertices[:, 1], 0.026 - creases.query(plan)[0])),
    ("clay_pale", within - 0.5), ("clay_light", within - 0.06)], "clay")

# --- stubs and door jambs --------------------------------------------------------------------
model.tube("stub", "clay_dark", [at(960, 690, 0.12), at(1000, 690, 0.12), at(1024, 690, 0.12)], [0.09, 0.075, 0.06], 8)
model.tube("stub", "clay_dark", [at(40, 540, 0.1), at(2, 538, 0.1)], [0.05, 0.02], 6)
for x, y, lean in ((484, 895, -0.02), (580, 870, 0.03), (578, 945, 0.03)):
    foot = at(x, y)
    model.tube("jamb", "clay_dark", [foot, foot + [lean * 0.3, 0.10, 0], foot + [lean, 0.19, -0.02]],
               [0.034, 0.03, 0.012], 7)
model.tube("inner_rail", "metal", spline([at(*p) for p in ((278, 565, 0.07), (283, 615, 0.05), (310, 640, 0.05),
                                                           (350, 650, 0.05))],
                                         6, closed=False), 0.022, 7)

# --- the tent: a diamond box let into the ring, under a leaning pyramid roof -----------------------
EAVES = 0.36
PEAK = 0.70
left, front, right = at(357, 192, EAVES), at(505, 307, EAVES), at(748, 226, EAVES)
back = left + right - front
foot = at(541, 392, 0.03)
peak = at(583, 76, PEAK)
eaves = [left, front, right, back]
feet = [foot + (corner - front) * [0.9, 0, 0.9] for corner in eaves]
for i, material in enumerate(("canvas", "canvas_shade", "canvas_shade", "canvas")):
    a, b = eaves[i], eaves[(i + 1) % 4]
    middle = (a + b + peak) / 3 + unit(np.cross(b - a, peak - a)) * 0.012  # the cloth bellies out a little
    model.add("tent_roof", material, [a, b, peak, middle], [(0, 1, 3), (1, 2, 3), (2, 0, 3)])
    model.add("tent_wall", "canvas", [feet[i], feet[(i + 1) % 4], b, a], [(0, 1, 2), (0, 2, 3)], smooth=False)
    model.tube("tent_strut", "strut", [a, b], 0.017, 8)
    model.tube("tent_strut", "strut", [a, peak], 0.017 if i == 1 else 0.012, 8)
    model.tube("tent_strut", "strut", [feet[i], a], 0.012, 8)
    model.tube("tent_strut", "strut", [feet[i], feet[(i + 1) % 4]], 0.011, 8)
    model.ellipsoid("tent_joint", "strut", a, 0.022, 6)
model.ellipsoid("tent_cap", "metal", peak, (0.04, 0.028, 0.035), 8)

model.save(HERE / "school0b0.glb")
