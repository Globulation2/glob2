#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Swimming pool level 1 (pool0b0), modelled by hand from its HD sprite.

`at(x, y, height)` takes a pixel of the 512 px HD sprite enlarged to 1536 px, and a
height in map tiles, so a part moves by pointing at a new place in the art. The back
is invented: the sprite does not show it. README.md beside this file has the steps.

    python content-src/gfx/authored/buildings/pool0b0.py    # rewrites pool0b0.glb
"""
import sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[3] / "tools/artwork"))
from building_mesh import Model, SpriteView, ring_faces, spline, unit  # noqa: E402

at = SpriteView(1536, tiles=4)
PIXEL = 4 / 1536  # tiles
model = Model("pool_level_1", {
    "clay": ((186, 134, 104), 0.6),
    "clay_light": ((208, 168, 116), 0.5),
    "clay_dark": ((140, 88, 66), 0.8),
    **{"water_%d" % i: ((62 + i, 134 + 3 * i, 146 + 3 * i), 0.15) for i in range(11)},  # middle to edge
    "water_edge": ((42, 132, 164), 0.15),
    "foam": ((122, 194, 204), 0.4),
    "team": ((60, 205, 85), 0.3),
})
UP = np.array([0.0, 1, 0])

# --- the rolled clay rim, one long bar round both pools -------------------------------------
WATER = 0.10  # height of the water's surface
SINK = 0.7    # height of the bar's middle, in radii: its underside is flat on the ground
AROUND = 20   # points around the bar
RIM = [  # (x, y, radius in pixels) of the bar's middle: from the inlet round the big pool ...
    (468, 1112, 40), (500, 1138, 48), (560, 1163, 57), (650, 1197, 62), (800, 1222, 66), (920, 1217, 65),
    (1040, 1190, 62), (1160, 1140, 60), (1265, 1076, 58), (1350, 992, 53), (1405, 910, 49), (1437, 815, 47),
    (1443, 720, 48), (1428, 600, 46), (1384, 493, 45), (1284, 368, 45), (1190, 291, 42), (1080, 232, 38),
    (950, 195, 37), (800, 190, 36), (650, 210, 38), (505, 271, 43), (403, 336, 45), (311, 452, 47), (252, 580, 49),
    (240, 700, 50), (246, 800, 51), (272, 880, 57), (312, 950, 49)]
LOOP = [  # ... and round the small one, from the inlet back to it
    (308, 975, 46), (230, 967, 45), (150, 992, 47), (95, 1050, 48), (80, 1125, 48), (97, 1210, 49), (150, 1280, 49),
    (225, 1318, 49), (300, 1322, 48), (380, 1295, 47), (445, 1240, 45), (472, 1170, 43), (468, 1112, 41)]


def bar(name, points):
    """A bar lying on the ground along (x, y, radius) pixels, with round ends."""
    path = spline(points, 10, closed=False)
    radius = path[:, 2] * PIXEL
    middle = np.array([at(x, y, SINK * r * PIXEL) for x, y, r in path])
    along = unit(np.gradient(middle * [1, 0, 1], axis=0))
    ends = np.linspace(np.pi / 2, 0.25, 6)
    middle = np.concatenate([[middle[0] - along[0] * radius[0] * np.sin(t) for t in ends], middle,
                             [middle[-1] + along[-1] * radius[-1] * np.sin(t) for t in ends[::-1]]])
    radius = np.concatenate([radius[0] * np.cos(ends), radius, radius[-1] * np.cos(ends[::-1])])
    along = np.concatenate([np.tile(along[0], (6, 1)), along, np.tile(along[-1], (6, 1))])
    angle = np.linspace(0, 2 * np.pi, AROUND, endpoint=False)[None, :, None]
    rings = middle[:, None] + radius[:, None, None] * (np.cos(angle) * UP + np.sin(angle) * np.cross(UP, along)[:, None])
    rings[..., 1] = np.maximum(rings[..., 1], 0)
    model.solid(name, "clay", rings.reshape(-1, 3), ring_faces(len(rings), AROUND))


def strip(name, material, rows):
    """A sheet through rows of points, seen from above."""
    rows = np.asarray(rows)
    n, wide = rows.shape[:2]
    corner = np.arange(n * wide).reshape(n, wide)
    a, b, c, d = (k.ravel() for k in (corner[:-1, :-1], corner[:-1, 1:], corner[1:, :-1], corner[1:, 1:]))
    faces, points = np.concatenate([np.stack([a, b, c], 1), np.stack([b, d, c], 1)]), rows.reshape(-1, 3)
    p, q, r = np.moveaxis(points[faces], 1, 0)
    model.add(name, material, points, faces if np.cross(q - p, r - p)[:, 1].sum() > 0 else faces[:, ::-1])


def crest(points, first, last):
    """The worn, pale top of a bar between two of its points, narrowing to nothing at its ends."""
    path = spline(points, 10, closed=False)
    middle = np.array([at(x, y, SINK * r * PIXEL) for x, y, r in path])
    side = np.cross(UP, unit(np.gradient(middle * [1, 0, 1], axis=0)))
    rows = []
    for i in range(first * 10, last * 10 + 1):
        t = (i - first * 10) / (last * 10 - first * 10)
        half = 0.34 * (np.sin(np.pi * t) ** 0.4) + 0.05 * np.sin(i * 0.7) * np.sin(np.pi * t)
        rows.append([middle[i] + path[i, 2] * PIXEL * 1.012 * (np.cos(a) * UP + np.sin(a) * side[i])
                     for a in np.linspace(-half, half, 7) - 0.05])
    strip("rim_crest", "clay_light", rows)


bar("rim", RIM)
bar("rim_small", LOOP)
for run in ((2, 6), (8, 13), (13, 18), (18, 22), (22, 27)):
    crest(RIM, *run)
for run in ((1, 5), (5, 8), (8, 11)):
    crest(LOOP, *run)

# Fine cracks across the bar.
rng = np.random.default_rng(3)
for points, count in ((RIM, 22), (LOOP, 9)):
    path = spline(points, 10, closed=False)
    for i in np.linspace(12, len(path) - 14, count).astype(int):
        x, y, r = path[i]
        r *= PIXEL
        along = unit((at(*path[i + 1][:2]) - at(*path[i - 1][:2])) * [1, 0, 1])
        start = rng.uniform(-1.3, 0.4)
        arc = np.linspace(start, start + rng.uniform(0.5, 1.1), 8)
        lean = rng.uniform(-0.25, 0.25)
        crack = [at(x, y, SINK * r) + r * 1.012 * (np.cos(a) * UP + np.sin(a) * np.cross(UP, along)) + along * r * lean * a
                 for a in arc]
        model.tube("crack", "clay_dark", crack, np.r_[0.001, np.full(6, 0.0035), 0.001], 5)

# --- water ------------------------------------------------------------------------------------


def surface(name, centre, points, bands):
    """Water inside a run of the rim, seen from `centre`; `bands`: (material, reach) outward."""
    outline = spline([at(x, y, SINK * r * PIXEL) for x, y, r in points], 10) * [1, 0, 1] + UP * WATER
    middle, inner = at(*centre, WATER), 0.0
    for material, reach in bands:
        rings = np.concatenate([middle + (outline - middle) * s for s in (inner, reach)])
        faces = np.array(ring_faces(2, len(outline)))
        a, b, c = np.moveaxis(rings[faces], 1, 0)
        model.add(name, material, rings, faces if np.cross(b - a, c - a)[:, 1].sum() > 0 else faces[:, ::-1])
        inner = reach


def shoreline(points):
    """Deeper blue where the water meets the bar."""
    path = spline(points, 10, closed=False)
    middle = np.array([at(x, y, SINK * r * PIXEL) for x, y, r in path]) * [1, 0, 1] + UP * (WATER + 0.004)
    away = np.cross(UP, unit(np.gradient(middle, axis=0)))
    strip("shoreline", "water_edge", [(m, m + d * (r + 11) * PIXEL) for m, d, r in zip(middle, away, path[:, 2])])


surface("water", (760, 690), RIM, [("water_%d" % i, reach) for i, reach in enumerate([*np.arange(1, 11) * 0.08, 1])])
surface("water_small", (280, 1140), LOOP, [("water_10", 1)])
shoreline(RIM[1:-1])
shoreline(LOOP[1:-1])
rng = np.random.default_rng(5)
for _ in range(46):  # froth in the inlet
    x, y = rng.normal((375, 1035), (32, 26))
    r = rng.uniform(5, 15) * PIXEL
    model.ellipsoid("foam", "foam", at(x, y, WATER), (r * 1.3, 0.012, r), 5)

# --- diving post: a clay stump with steps, and the team-colour board -------------------------------
POST = 0.86  # height of its flat top
foot, head = at(1070, 1366), at(1086, 1207, POST)
STUMP = [  # (radius in pixels, height)
    (122, 0), (133, 0.05), (134, 0.12), (124, 0.22), (108, 0.34), (96, 0.46), (88, 0.58), (81, 0.70), (75, 0.79),
    (66, 0.845), (52, POST), (0, POST)]
turn = np.linspace(0, 2 * np.pi, 48, endpoint=False)
profile = spline(STUMP[:-1], 4, closed=False)
profile = np.vstack([profile, STUMP[-1]])
rings = []
for r, h in profile:
    lump = 1 + 0.035 * (1 - h) * np.sin(3 * turn + 1.0) + 0.02 * (1 - h) * np.sin(5 * turn + 4 * h)
    middle = foot + (head - foot) * [h / POST, 0, h / POST]
    around = np.stack([np.cos(turn), 0 * turn, np.sin(turn)], 1)
    rings.append(middle * [1, 0, 1] + UP * h + (r * PIXEL * lump)[:, None] * around)
model.solid("post", "clay", np.concatenate(rings), ring_faces(len(rings), 48))


def on_post(turn, height, distance=0.0):
    r = np.interp(height, profile[:-1, 1], profile[:-1, 0]) * PIXEL + distance
    middle = foot + (head - foot) * [height / POST, 0, height / POST]
    return middle * [1, 0, 1] + UP * height + r * np.array([np.cos(turn), 0, np.sin(turn)])


for height in (0.13, 0.27, 0.41, 0.55, 0.69):  # steps up the front
    step = [on_post(a, height + 0.012 * np.sin(5 * a), 0.012) for a in np.linspace(0.75, 1.45, 9)]
    model.tube("step", "clay_dark", step, np.r_[0.012, np.full(7, 0.026), 0.012], 8)
    model.tube("step", "clay", np.array(step) + UP * 0.018, np.r_[0.012, np.full(7, 0.027), 0.012], 8)
model.tube("post_crest", "clay_light", [on_post(1.95 - 0.1 * h, h, -0.030) for h in np.linspace(0.12, 0.76, 14)],
           np.r_[0.02, np.full(12, 0.045), 0.02], 10)
model.tube("post_lip", "clay_light", [on_post(a, 0.80, -0.018) for a in np.linspace(0.5, 2.9, 24)],
           np.r_[0.01, np.full(22, 0.028), 0.01], 8)

BOARD = POST + 0.05
tail, tip = at(1090, 1172, BOARD), at(1002, 935, BOARD + 0.02)
across = unit(np.cross(tip - tail, UP))
for a, b, wide, thick in ((0, 0.5, (0.062, 0.055), 0.022), (0.5, 1, (0.055, 0.044), 0.022)):
    ends = []
    for t, w in ((a, wide[0]), (b, wide[1])):
        middle = tail + (tip - tail) * t
        ends.append([middle + across * s * w + UP * d for s, d in ((1, thick), (1, -thick), (-1, -thick), (-1, thick))])
    model.loft("board", "team", *ends)
model.tube("board", "team", [tail - UP * 0.022, tail + UP * 0.022], 0.062, 20)
model.tube("board", "team", [tip - UP * 0.022, tip + UP * 0.022], 0.044, 20)
model.tube("board_mount", "clay_dark", [tail - UP * 0.07, tail - UP * 0.02], 0.045, 14)

model.save(HERE / "pool0b0.glb")
