#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The swarm (swarm0b0), modelled by hand from its HD sprite.

`at(x, y, height)` takes a pixel of the 512 px HD sprite enlarged to 1536 px, and a
height in map tiles, so a part moves by pointing at a new place in the art. The whole
hive is team-coloured: every `team...` material is a shade of it. The outside of the
wall is invented, and so is how far the front spires lean over the dome. The art looks
drawn from a lower camera than the other buildings, so the dome is slightly oval here.
README.md beside this file has the steps.

    python content-src/gfx/authored/buildings/swarm0b0.py    # rewrites swarm0b0.glb
"""

import sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[3] / "tools/artwork"))
from building_mesh import Model, SpriteView, ring_faces, spline, unit  # noqa: E402

at = SpriteView(1536, tiles=4)
model = Model(
    "swarm",
    {
        "team": ((34, 205, 88), 0.3),
        "team_pale": ((150, 232, 180), 0.35),
        "team_light": ((86, 212, 128), 0.3),
        "team_lime": ((78, 226, 84), 0.3),
        "team_dark": ((18, 150, 78), 0.4),
        "team_tip": ((20, 160, 104), 0.25),
        "team_aqua": ((62, 230, 172), 0.2),
    },
)
UP = np.array([0.0, 1, 0])
PIXEL = 4 / 1536  # tiles


def painted(name, vertices, faces, paint):
    """A closed surface of ring_faces quads in several materials: paint(centres, normals) names one per quad."""
    vertices, faces = np.asarray(vertices, float), np.asarray(faces, int)
    model.solid(name, "team", vertices, faces)
    triangles, normals = model.parts[(name, "team")].pop()
    if not model.parts[(name, "team")]:
        del model.parts[(name, "team")]
    corners = vertices[faces]
    cross = np.cross(corners[:, 1] - corners[:, 0], corners[:, 2] - corners[:, 0])
    real = np.linalg.norm(cross, axis=1) > 1e-10  # the faces Model.add keeps
    centres = np.repeat(corners.mean(1).reshape(-1, 2, 3).mean(1), 2, 0)[real]
    material = paint(centres, unit(normals.mean(1)))
    for one in dict.fromkeys(material):
        chosen = material == one
        model.parts.setdefault((name, str(one)), []).append((triangles[chosen], normals[chosen]))


def grain(points, seed, stretch=0.35, fine=5):
    """Smooth noise in about -1..1, drawn out vertically like the veins in the crystal."""
    rng = np.random.default_rng(seed)
    total = np.zeros(len(points))
    for _ in range(7):
        wave = rng.normal(size=3) * (fine, fine * stretch, fine)
        total += np.sin(points @ wave + rng.uniform(0, 6.3))
    return total / 3


# --- four spires -----------------------------------------------------------------------------
def spire(name, tip, height, base, edges, seed, depth=1.0, flutes=5, tip_length=0.22):
    """A crystal horn. `edges` lists (y, left x, right x) down the art; `base` is the
    middle of its foot. It rises steeply, then leans the rest of the way to the tip."""
    y, left, right = np.array(edges, float).T
    top, rings, around = tip[1], [], 48
    turn = np.linspace(0, 2 * np.pi, around, endpoint=False)
    steps = np.r_[np.linspace(0, 0.9, 50), 0.93, 0.955, 0.975, 0.99, 1]
    for t in steps:
        row = base[1] + (top - base[1]) * t
        lo, hi = np.interp(row, y, left), np.interp(row, y, right)
        middle = at((lo + hi) / 2, row, height * t * (1 + 0.22 * (1 - t)))
        half = max((hi - lo) / 2, 0.5) * PIXEL
        groove = 0.10 * (1 - t) ** 0.7 * (1 - np.cos(flutes * turn + seed + 0.7 * t)) * np.abs(np.sin(turn)) ** 0.5
        ring = np.stack([np.cos(turn), 0 * turn, np.sin(turn) * depth], 1) * (half * (1 - groove))[:, None]
        rings.append(ring + middle)
    foot = rings[0].mean(0)
    vertices = np.concatenate([[foot] * around, *rings, [rings[-1].mean(0)] * around])

    def paint(centres, normals):
        veins, high = grain(centres, seed, 0.3, 4), centres[:, 1] / height
        out = np.full(len(centres), "team_light", object)
        out[normals[:, 0] > 0.55] = "team"
        out[(np.abs(veins - 0.2) < 0.11) & (high < 0.8)] = "team_lime"
        out[(normals[:, 0] < -0.75) | (high < 0.05 + 0.03 * veins)] = "team_pale"
        out[high > 1 - tip_length + 0.07 * veins + 0.10 * np.abs(normals[:, 0])] = "team_tip"
        return out

    painted(name, vertices, ring_faces(len(rings) + 2, around), paint)


spire(
    "spire_front_left",
    (40, 125),
    3.9,
    (258, 1230),
    [
        (125, 38, 42),
        (135, 33, 52),
        (160, 28, 64),
        (200, 27, 80),
        (300, 33, 117),
        (400, 47, 149),
        (500, 60, 181),
        (600, 75, 206),
        (700, 91, 222),
        (800, 105, 238),
        (900, 115, 262),
        (1000, 124, 285),
        (1100, 146, 305),
        (1160, 158, 318),
        (1215, 168, 335),
    ],
    seed=2,
)
spire(
    "spire_front_right",
    (1180, 180),
    3.8,
    (1078, 1232),
    [
        (180, 1178, 1182),
        (190, 1168, 1188),
        (215, 1158, 1193),
        (300, 1142, 1196),
        (400, 1120, 1195),
        (500, 1103, 1191),
        (600, 1086, 1185),
        (700, 1072, 1179),
        (800, 1060, 1172),
        (900, 1052, 1168),
        (1000, 1035, 1163),
        (1100, 1020, 1158),
        (1220, 1000, 1156),
    ],
    seed=5,
)
spire(
    "spire_back_left",
    (322, 226),
    3.3,
    (385, 915),
    [
        (226, 312, 332),
        (235, 300, 339),
        (260, 286, 347),
        (300, 276, 360),
        (400, 275, 385),
        (500, 283, 411),
        (600, 292, 435),
        (660, 295, 448),
        (750, 292, 480),
        (915, 285, 500),
    ],
    seed=9,
    depth=0.5,
    tip_length=0.25,
)
spire(
    "spire_back_right",
    (820, 25),
    4.0,
    (808, 915),
    [
        (25, 817, 823),
        (35, 811, 829),
        (60, 805, 835),
        (100, 799, 841),
        (200, 787, 850),
        (300, 780, 857),
        (400, 777, 861),
        (500, 773, 865),
        (560, 762, 867),
        (700, 752, 868),
        (915, 745, 870),
    ],
    seed=12,
    tip_length=0.25,
)
model.ellipsoid(
    "spire_back_left", "team_tip", at(295, 264, 3.17), (0.045, 0.08, 0.045), 10
)  # its broken second point


# --- roots: ridges running up the spires' inner sides from lobed feet ------------------------
def root(path, radius, material):
    path = spline([at(*p) for p in path], 8, closed=False)
    where = np.linspace(0, 1, len(radius))
    model.tube("root", material, path, np.interp(np.linspace(0, 1, len(path)), where, radius), 14)


root(
    [(318, 1218, 0), (306, 1120, 0.45), (278, 960, 1.15), (240, 800, 1.85), (205, 640, 2.4)],
    [0.082, 0.07, 0.055, 0.035, 0.006],
    "team",
)
root([(215, 1240, 0), (185, 1110, 0.55), (150, 930, 1.25), (130, 780, 1.8)], [0.10, 0.08, 0.05, 0.008], "team_pale")
root(
    [(988, 1238, 0), (1003, 1130, 0.45), (1035, 990, 1.05), (1062, 840, 1.6), (1085, 690, 2.1)],
    [0.152, 0.12, 0.07, 0.035, 0.006],
    "team_light",
)
root([(1118, 1240, 0), (1135, 1130, 0.45), (1148, 980, 1.0)], [0.10, 0.06, 0.006], "team_pale")


# --- the wall: a pleated crystal sheet from spire to spire, open to the viewer ---------------
WALL = [  # (x, y) on the ground, and the y of the top edge above it
    (232, 1130, 700),
    (262, 1040, 640),
    (300, 975, 652),
    (345, 955, 655),
    (400, 938, 650),
    (445, 925, 660),
    (485, 912, 683),
    (520, 902, 652),
    (560, 880, 596),
    (600, 864, 553),
    (640, 856, 603),
    (700, 864, 612),
    (740, 886, 606),
    (770, 910, 560),
    (820, 925, 570),
    (868, 950, 598),
    (890, 985, 588),
    (915, 1015, 655),
    (945, 1040, 728),
    (975, 1065, 752),
    (1010, 1100, 762),
    (1045, 1140, 782),
    (1080, 1180, 800),
]
line = spline(WALL, 11, closed=False)
SHEET = len(line)
ground = np.array([at(x, y) for x, y, _ in line])
top = (line[:, 1] - line[:, 2]) * PIXEL / at.cos
ragged = np.random.default_rng(3).uniform(-1, 1, SHEET)
top += 0.06 + 0.02 * (ragged + np.roll(ragged, 1)) * np.sin(np.linspace(0, np.pi, SHEET)) ** 0.2
along = unit(np.gradient(ground, axis=0))
outward = np.cross(along, UP)
if (outward * (ground - at(640, 1035))).sum() < 0:
    outward = -outward
walked = np.r_[0, np.cumsum(np.linalg.norm(np.diff(ground, axis=0), axis=1))]
pleat = 0.6 * np.sin(walked * 41) + 0.7 * np.sin(walked * 17 + 1) + 0.4 * np.sin(walked * 67 + 2 * np.sin(walked * 5))
levels = []
for share, thick, fold in (
    (0, 0, 0.6),
    (0, 0.075, 0.6),
    (0.04, 0.08, 0.7),
    *((s, 0.075 - 0.045 * s, 1) for s in np.linspace(0.09, 0.87, 14)),
    (0.94, 0.026, 0.7),
    (1, 0.012, 0.6),
    (1.01, 0, 0.6),
):
    middle = ground + outward * (0.03 * fold * pleat - 0.05 * share)[:, None] + UP * (top * share)[:, None]
    levels.append(np.vstack([middle + outward * thick, (middle - outward * thick)[::-1]]))


def paint_wall(centres, normals):
    nearest = np.argmin(np.linalg.norm(ground[None, :, [0, 2]] - centres[:, None][:, :, [0, 2]], axis=2), 1)
    veins, share = grain(centres, 21, 0.3, 6), centres[:, 1] / top[nearest]
    out = np.full(len(centres), "team", object)
    out[np.abs(veins) < 0.12] = "team_lime"
    out[veins < -0.75] = "team_light"
    out[veins > 0.8] = "team_dark"
    out[share > 0.9 + 0.06 * veins] = "team_tip"
    out[(share < 0.10 + 0.05 * veins)] = "team_dark"
    out[share < 0.035] = "team_pale"
    return out


painted("wall", np.concatenate(levels), ring_faces(len(levels), 2 * SHEET), paint_wall)

# --- the dome in the middle ------------------------------------------------------------------
DOME = np.array([0.572, 0.55, 0.512])  # half width, height, half depth
LIP = 0.10  # height of the pale foot
hall = at(640, 1052)
turn = np.linspace(0, 2 * np.pi, 96, endpoint=False)
rings = []
for spread, y in ((0, 0), (0.97, 0), (1, 0.02), (1, 0.07), (0.985, LIP), (0.955, LIP + 0.004)):
    rings.append(np.stack([np.cos(turn) * spread * DOME[0], 0 * turn + y, np.sin(turn) * spread * DOME[2]], 1))
for lift in np.linspace(0, np.pi / 2, 32):
    rings.append(
        np.stack(
            [
                np.cos(turn) * np.cos(lift) * 0.95 * DOME[0],
                0 * turn + LIP + (DOME[1] - LIP) * np.sin(lift),
                np.sin(turn) * np.cos(lift) * 0.95 * DOME[2],
            ],
            1,
        )
    )


def paint_dome(centres, normals):
    around = np.degrees(np.arctan2(centres[:, 2] - hall[2], centres[:, 0] - hall[0])) % 360
    veins, high = grain(centres, 33, 0.8, 6), centres[:, 1]
    out = np.full(len(centres), "team", object)
    out[(around > 45) & (around < 128) & (high < 0.40)] = "team_tip"  # broad teal panel facing the viewer
    out[((around > 50) & (around < 122) & (high >= 0.40)) | ((around > 235) & (around < 300))] = "team_aqua"
    for start in (28, 84, 168, 290):  # veins running down from the top
        out[np.abs(around - start - 14 * np.sin(9 * high + start) - 5 * veins) < 3 + 2 * veins] = "team_lime"
    out[high < LIP + 0.006] = "team_pale"
    return out


painted("dome", np.concatenate(rings) + hall, ring_faces(len(rings), len(turn)), paint_dome)

model.save(HERE / "swarm0b0.glb")
