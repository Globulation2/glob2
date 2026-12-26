#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Racetrack level 2 (racetrack1b0), modelled by hand from its HD sprite.

`at(x, y, height)` takes a pixel of the 768 px HD sprite enlarged to 1536 px, and a
height in map tiles, so a part moves by pointing at a new place in the art. The backs of
the tower and huts, and the posts under the raised track, are invented. README.md beside
this file has the steps.

    python content-src/gfx/authored/buildings/racetrack1b0.py    # rewrites racetrack1b0.glb
"""

import sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[3] / "tools/artwork"))
from building_mesh import Model, SpriteView, ring_faces, spline, unit  # noqa: E402

at = SpriteView(1536, tiles=6)
model = Model(
    "racetrack_level_2",
    {
        "bone": ((224, 200, 190), 0.6),
        "bone_mid": ((160, 120, 110), 0.7),
        "brick": ((108, 62, 56), 0.85),
        "brick_dark": ((62, 36, 35), 0.95),
        "slate": ((140, 120, 111), 0.8),
        "hide": ((128, 94, 84), 0.8),
        "team": ((60, 225, 70), 0.35),
    },
)
UP = np.array([0.0, 1, 0])
FULL = np.linspace(0, 2 * np.pi, 36, endpoint=False)  # once round, for ovals


# --- helpers ---------------------------------------------------------------------------------
def pipe(name, material, path, radius, sides=7, steps=4, closed=False, flatten=None):
    """A bar through points (x, y, height) of the art; `radius` may be a list spread along it."""
    line = spline([at(*p) for p in path], steps, closed=closed)
    if np.ndim(radius):
        radius = np.interp(np.linspace(0, 1, len(line)), np.linspace(0, 1, len(radius)), radius)
    model.tube(name, material, line, radius, sides, closed=closed, flatten=flatten)


def bundle(name, path, strands=4, twist=0.9, steps=5):
    """Track: bone strands wound round a dark core. `path` lists (x, y, height, half width)."""
    path = spline(path, steps, closed=False)
    line, wide = np.array([at(*p) for p in path[:, :3]]), path[:, 3]
    along = unit(np.gradient(line, axis=0))
    side = unit(np.cross(UP, along))
    lift = np.cross(along, side)
    walked = np.r_[0, np.cumsum(np.linalg.norm(np.diff(line, axis=0), axis=1))]
    model.tube(name, "brick", line, wide * 0.84, 8)
    for k in range(strands):
        a = 2 * np.pi * k / strands + twist * walked
        offset = wide * 0.62
        model.tube(
            name,
            "bone_mid" if k % 3 == 2 else "bone",
            line + (offset * np.cos(a))[:, None] * side + (offset * np.sin(a))[:, None] * lift,
            wide * 0.40,
            6,
        )


def oval(centre, rx, rz, angle, height=0.0):
    """Points round an oval; angle 0 is right, pi / 2 the front."""
    angle = np.asarray(angle, float)
    return (
        np.stack(
            [rx * np.cos(angle), np.broadcast_to(np.asarray(height, float), angle.shape), rz * np.sin(angle)], -1
        )
        + centre
    )


def drum(name, material, centre, profile, squash=1.0, sides=36):
    """A (radius, height) profile turned about `centre`, `squash` times as deep as wide."""
    angle = np.linspace(0, 2 * np.pi, sides, endpoint=False)
    rings = [oval(centre, r, r * squash, angle, y) for r, y in profile]
    model.solid(name, material, np.concatenate(rings), ring_faces(len(rings), sides))


def hoop(name, material, centre, rx, rz, height, radius, sides=6):
    model.tube(name, material, oval(centre, rx, rz, FULL, height), radius, sides, closed=True)


def ribs(name, material, centre, rx, rz, angles, low, high, radius, lean=1.0):
    for a in angles:
        foot, head = oval(centre, rx, rz, a, low), oval(centre, rx * lean, rz * lean, a, high)
        model.tube(name, material, np.linspace(foot, head, 3), radius, 6)


def arches(name, material, centre, rx, rz, angles, spring, rise, radius):
    """Pointed arches from each angle to the next."""
    for a, b in zip(angles[:-1], angles[1:]):
        t = np.linspace(0, 1, 7)
        model.tube(
            name,
            material,
            oval(centre, rx, rz, a + (b - a) * t, spring + rise * (1 - np.abs(2 * t - 1) ** 1.6)),
            radius,
            5,
        )


def flag(foot, top, sweep):
    """A mast and its streamer, both traced; `foot` and `top` share a ground point."""
    model.tube("mast", "bone_mid", [foot, (foot + top) / 2, top], 0.018, 6)
    line = spline([top + [dx, dy, 0.01] for dx, dy in sweep], 6, closed=False)
    model.tube("flag", "team", line, np.linspace(0.075, 0.03, len(line)), 6, flatten=[0, 0, 1])


# --- the round tower -------------------------------------------------------------------------
TOWER = 2.55  # height of its crown
FLOOR = 1.95  # height of the open upper floor
tower = at(1241, 502)
SIDES = 54
turn = np.linspace(0, 2 * np.pi, SIDES, endpoint=False)
# The crown is cut away toward the viewer's right, where the round platform stands out.
cut = np.clip((62 - np.abs((np.degrees(turn) - 56 + 180) % 360 - 180)) / 24, 0, 1)
cut = cut**2 * (3 - 2 * cut)
crown = TOWER - (TOWER - FLOOR - 0.05) * cut
flare = 0.655 - 0.095 * cut
model.solid(
    "tower_wall",
    "brick",
    np.concatenate(
        [
            oval(tower, 0.60, 0.60, turn, 0),
            oval(tower, 0.60, 0.60, turn, 0.08),
            oval(tower, 0.565, 0.565, turn, 0.14),
            oval(tower, 0.555, 0.555, turn, 1.0),
            oval(tower, 0.565, 0.565, turn, 1.75),
            oval(tower, 0.60, 0.60, turn, crown - 0.32),
            oval(tower, flare, flare, turn, crown - 0.12),
            oval(tower, flare, flare, turn, crown),
            oval(tower, flare - 0.13, flare - 0.13, turn, crown),
            oval(tower, 0.49, 0.49, turn, FLOOR + 0.01),
            oval(tower, 0, 0, turn, FLOOR),
        ]
    ),
    ring_faces(11, SIDES),
)
for rim, lift, thick in ((0.0, 0.0, 0.036), (-0.13, 0.01, 0.026), (0.012, -0.13, 0.022)):
    model.tube(
        "tower_crown",
        "bone" if lift == 0.01 else "bone_mid",
        oval(tower, flare + rim, flare + rim, turn, crown + lift),
        thick,
        6,
        closed=True,
    )
model.solid(
    "tower_floor",
    "slate",
    np.concatenate([oval(tower, r, r, turn, FLOOR + h) for r, h in ((0.485, 0), (0.485, 0.03), (0, 0.03))]),
    ring_faces(3, SIDES),
)
# outer dress: ribs, arcades and dark windows
bays = np.linspace(0, 2 * np.pi, 17) + 0.1
for low, high, size in ((0.10, 0.62, 0.030), (0.72, 1.22, 0.026), (1.30, 1.84, 0.026)):
    ribs("tower_rib", "bone_mid", tower, 0.575, 0.575, bays[:-1], low, high, size)
    arches("tower_arch", "bone", tower, 0.58, 0.58, bays, high - 0.16, 0.17, 0.020)
    hoop("tower_course", "bone_mid", tower, 0.572, 0.572, high + 0.05, 0.030)
    for a in (bays[:-1] + bays[1:]) / 2:
        edge = [
            oval(tower, 0.572, 0.572, a + s, y)
            for s, y in (
                (-0.11, low + 0.05),
                (0.11, low + 0.05),
                (0.11, high - 0.12),
                (0, high - 0.02),
                (-0.11, high - 0.12),
            )
        ]
        inner = [tower + (p - tower) * [0.9, 1, 0.9] for p in edge]
        model.loft("tower_window", "brick_dark", inner, edge)
ribs(
    "tower_bracket",
    "bone_mid",
    tower,
    0.58,
    0.58,
    [a for a in bays[:-1] if not 10 < np.degrees(a) % 360 < 118],
    1.9,
    2.42,
    0.022,
    1.12,
)
# inside the crown: back wall with ribs, a middle post, an arch, stairs
ribs(
    "tower_inside",
    "brick_dark",
    tower,
    0.50,
    0.50,
    np.radians([190, 215, 240, 262, 285, 310, 335]),
    FLOOR,
    TOWER - 0.05,
    0.026,
)
arches(
    "tower_inside",
    "bone",
    tower,
    0.49,
    0.49,
    np.radians([190, 215, 240, 262, 285, 310, 335]),
    TOWER - 0.22,
    0.12,
    0.014,
)
post = tower + [0.07, 0, -0.12]
model.tube("tower_post", "bone_mid", [post + UP * FLOOR, post + UP * 2.2, post + UP * 2.45], [0.05, 0.034, 0.03], 8)
for y in (2.05, 2.22, 2.38):
    model.ellipsoid("tower_post", "bone", post + UP * y, (0.052, 0.022, 0.052), 6)
for step in range(9):
    a = np.radians(150 + step * 14)
    model.loft(
        "tower_stairs",
        "slate" if step % 2 else "bone_mid",
        *(
            [oval(tower, r, r, a + s, y) for r, s in ((0.24, -0.11), (0.47, -0.11), (0.47, 0.11), (0.24, 0.11))]
            for y in (FLOOR, FLOOR + 0.06 + step * 0.045)
        ),
    )

# the round platform on its column
dish = at(1350, 526)
DISH = 2.06
model.lathe(
    "dish",
    "slate",
    dish,
    [(0.10, 1.72), (0.30, 1.80), (0.45, DISH - 0.07), (0.45, DISH), (0.24, DISH - 0.01), (0, DISH - 0.01)],
    48,
)
hoop("dish_rim", "bone", dish, 0.462, 0.40, DISH + 0.01, 0.045, 10)
hoop("dish_rim", "bone_mid", dish, 0.45, 0.42, DISH - 0.09, 0.035)
well = dish + [-0.12, 0, -0.10]
model.lathe(
    "dish_well",
    "brick_dark",
    well,
    [(0.29, DISH - 0.05), (0.29, DISH + 0.08), (0.25, DISH + 0.08), (0.24, DISH + 0.02), (0, DISH + 0.02)],
    40,
)
hoop("dish_well_rim", "bone", well, 0.28, 0.28, DISH + 0.09, 0.026)
for a in np.radians(range(-20, 200, 22)):
    model.ellipsoid("dish_knob", "bone", oval(dish, 0.47, 0.42, a, DISH - 0.03), 0.034, 5)
column = at(1298, 530)
model.lathe(
    "column",
    "bone_mid",
    column,
    [(0, 0), (0.33, 0), (0.33, 0.06), (0.30, 0.1), (0.285, 1.0), (0.29, 1.55), (0.36, 1.86), (0, 1.86)],
    32,
)
stiles = np.radians(np.arange(-40, 150, 24))
ribs("column_rib", "bone", column, 0.295, 0.295, stiles, 0.55, 1.6, 0.026)
arches("column_arch", "bone", column, 0.30, 0.30, stiles, 1.5, 0.16, 0.017)
arches("column_arch", "bone", column, 0.30, 0.30, stiles, 0.62, 0.16, 0.017)
hoop("column_course", "brick", column, 0.30, 0.30, 0.98, 0.03)
# the square buttress at its foot
corner = at(1352, 560)
for low, high, half, material in (
    (0, 0.06, 0.17, "bone_mid"),
    (0.06, 0.52, 0.14, "brick"),
    (0.52, 0.58, 0.165, "bone_mid"),
):
    model.loft(
        "buttress",
        material,
        *(
            [corner + [x * half, y, z * half * 0.8] for x, z in ((1, 1), (1, -1), (-1, -1), (-1, 1))]
            for y in (low, high)
        ),
    )
for x in (-1, -0.33, 0.33, 1):
    model.tube("buttress", "bone", [corner + [x * 0.14, 0.04, 0.115], corner + [x * 0.14, 0.54, 0.115]], 0.018, 6)
for x in (-1, 1):
    model.tube(
        "buttress",
        "bone_mid",
        [corner + [x * 0.15, 0.55, 0], corner + [x * 0.15, 0.66, 0], corner + [x * 0.15, 0.74, 0]],
        [0.03, 0.02, 0.002],
        6,
    )

wave = ((0, 0), (0.08, -0.05), (0.17, -0.04), (0.27, -0.09), (0.33, -0.12))
back = tower + [0.04, 0, -0.60]
flag(back + UP * 2.5, back + UP * 2.78, wave)
flag(post + UP * 2.4, post + UP * 2.62, wave)
inside = tower + [-0.21, 0, -0.02]
flag(inside + UP * FLOOR, inside + UP * 2.48, wave)


# --- the upper loop of track -----------------------------------------------------------------
def channel(name, path, wall=0.045, steps=5, solid=False):
    """A raised trough: a slate floor between two bone kerbs. `path` lists
    (x, y, height, half width, extra height of its left kerb); `solid` fills it down
    to the ground."""
    path = spline(path, steps, closed=False)
    line = np.array([at(*p) for p in path[:, :3]])
    along = unit(np.gradient(line * [1, 0, 1], axis=0))
    side = np.cross(UP, along)
    wide, bank = path[:, 3:4], path[:, 4:5]
    left, right = line + side * wide + UP * bank, line - side * wide
    under = UP * (path[:, 2:3] - 0.01) if solid else UP * 0.10
    rows = [
        left,
        right,
        right - under,
        line - under * (1 if solid else 1.7),
        left - under - UP * bank * (1 if solid else 0.5),
    ]
    vertices = np.stack(rows, 1).reshape(-1, 3)
    model.solid(
        name,
        "slate",
        np.vstack([vertices, [line[0]] * 5, [line[-1]] * 5]),
        [f for f in ring_faces(len(line), 5)]
        + [(len(line) * 5, (i + 1) % 5, i) for i in range(5)]
        + [(len(line) * 5 + 5, (len(line) - 1) * 5 + i, (len(line) - 1) * 5 + (i + 1) % 5) for i in range(5)],
    )
    for edge, material in ((left, "bone"), (right, "bone")):
        model.tube(name + "_kerb", material, edge, wall, 8)
        model.tube(name + "_kerb", "bone_mid", edge - UP * 0.07, wall * 0.8, 6)


channel(
    "loop_back",
    [
        (1125, 268, 1.22, 0.115, 0),
        (1010, 280, 1.02, 0.11, 0),
        (900, 300, 0.82, 0.11, 0),
        (800, 333, 0.62, 0.11, 0),
        (715, 368, 0.45, 0.12, 0),
    ],
)  # a flying ramp up to the tower
channel(
    "loop_bank",
    [
        (735, 366, 0.42, 0.12, 0),
        (675, 390, 0.40, 0.13, 0.02),
        (625, 430, 0.38, 0.15, 0.05),
        (606, 480, 0.35, 0.155, 0.06),
        (622, 530, 0.30, 0.15, 0.05),
        (655, 566, 0.22, 0.135, 0.02),
        (690, 582, 0.16, 0.10, 0),
    ],
    solid=True,
)
pipe("loop_spur", "bone", [(662, 512, 0.24), (690, 540, 0.2), (724, 553, 0.16)], [0.05, 0.06, 0.05], 10)
bundle(
    "loop_front",
    [
        (750, 478, 0.16, 0.085),
        (820, 500, 0.15, 0.085),
        (910, 518, 0.14, 0.08),
        (1010, 524, 0.14, 0.08),
        (1125, 508, 0.14, 0.075),
    ],
)

# the turret inside the bend
turret = at(703, 470)
model.lathe(
    "turret",
    "brick",
    turret,
    [(0, 0), (0.24, 0), (0.24, 0.05), (0.20, 0.09), (0.19, 0.5), (0.25, 0.62), (0, 0.62)],
    32,
)
studs = np.linspace(0, 2 * np.pi, 13)
ribs("turret_rib", "bone_mid", turret, 0.20, 0.20, studs[:-1], 0.04, 0.58, 0.022, 1.12)
arches("turret_arch", "bone", turret, 0.215, 0.215, studs, 0.44, 0.12, 0.014)
model.lathe(
    "turret_roof",
    "bone_mid",
    turret,
    [(0.27, 0.60), (0.275, 0.65), (0.17, 0.74), (0.08, 0.90), (0.045, 1.0), (0, 1.0)],
    32,
)
hoop("turret_eave", "bone", turret, 0.262, 0.262, 0.635, 0.030)
ribs("turret_roof_rib", "bone", turret, 0.25, 0.25, studs[:-1:2], 0.66, 0.96, 0.014, 0.18)
spire = turret + [-0.03, 0, 0]
model.tube(
    "turret_spire",
    "bone",
    [
        spire + UP * 0.9,
        spire + UP * 1.2 + [-0.02, 0, 0],
        spire + UP * 1.5 + [-0.03, 0, 0],
        spire + UP * 1.62 + [-0.035, 0, 0],
        spire + UP * 1.80 + [-0.045, 0, 0],
    ],
    [0.055, 0.042, 0.03, 0.046, 0.012],
    8,
)
flag(
    spire + UP * 1.7 + [-0.04, 0, 0],
    spire + UP * 1.84 + [-0.045, 0, 0],
    ((0, 0), (0.09, -0.02), (0.18, -0.06), (0.28, -0.05), (0.37, -0.09)),
)

# --- the long rail to the left hut, and that hut ---------------------------------------------
pipe(
    "rail",
    "bone",
    [(572, 516, 0.16), (450, 584, 0.2), (320, 652, 0.25), (185, 716, 0.3)],
    [0.10, 0.075, 0.055, 0.045],
    10,
)
pipe(
    "rail",
    "brick",
    [(572, 524, 0.12), (450, 592, 0.16), (320, 659, 0.21), (185, 722, 0.26)],
    [0.085, 0.06, 0.045, 0.035],
    8,
)
hut = at(122, 824)
for centre, rx, rz, height in ((hut, 0.385, 0.32, 0.18), (at(216, 778), 0.135, 0.17, 0.22)):
    for low, high, spread in ((0, 0.05, 1.0), (0.05, height, 0.90)):
        model.solid(
            "hut_wall",
            "brick",
            np.concatenate(
                [
                    oval(centre, rx * s, rz * s, FULL, y)
                    for s, y in ((0, low), (spread, low), (spread, high), (0, high))
                ]
            ),
            ring_faces(4, len(FULL)),
        )
    model.solid(
        "hut_roof",
        "hide" if rx > 0.2 else "slate",
        np.concatenate(
            [
                oval(centre, rx * s, rz * s, FULL, height + y)
                for s, y in ((0, -0.03), (1, -0.03), (1.04, 0.01), (0.97, 0.03), (0.6, 0.07), (0.3, 0.085), (0, 0.09))
            ]
        ),
        ring_faces(7, len(FULL)),
    )
    hoop("hut_eave", "bone", centre, rx * 1.02, rz * 1.02, height, 0.036, 10)
    ribs("hut_rib", "bone_mid", centre, rx * 0.93, rz * 0.93, np.linspace(0, 2 * np.pi, 15)[:-1], 0, height, 0.022)
model.loft(
    "hut_skylight",
    "bone",
    *([at(x, y, 0.275 + h) for x, y in ((96, 764), (128, 766), (136, 790), (108, 786))] for h in (0, 0.02)),
)
pipe("hut_seam", "bone", [(96, 834, 0.24), (106, 854, 0.22), (112, 872, 0.16)], [0.02, 0.035, 0.03], 8)
pipe("hut_ridge", "brick_dark", [(142, 740, 0.24), (160, 775, 0.27), (196, 820, 0.24)], 0.02, 6)
pipe("hut_mast", "brick_dark", [(66, 768, 0.22), (62, 720, 0.55), (48, 682, 0.80)], [0.035, 0.025, 0.012], 6)
pipe("hut_mast", "brick_dark", [(52, 690, 0.80), (95, 706, 0.68), (140, 730, 0.24)], 0.013, 6)
model.ellipsoid("hut_mast", "bone_mid", at(48, 682, 0.85), 0.025, 6)
bundle(
    "track_left",
    [
        (128, 880, 0.14, 0.10),
        (142, 940, 0.13, 0.115),
        (150, 1000, 0.13, 0.11),
        (160, 1060, 0.13, 0.12),
        (168, 1200, 0.13, 0.12),
    ],
)

# --- the great hut, lower left: an open basin under a leaning roof ---------------------------
hall = at(275, 1348)
RX, RZ = 0.67, 0.65  # half sizes of its base
model.solid(
    "hall_base",
    "slate",
    np.concatenate(
        [
            oval(hall, RX * s, RZ * s, FULL, y)
            for s, y in ((0, 0), (1, 0), (1.02, 0.04), (1.0, 0.13), (0.88, 0.13), (0.86, 0.07), (0, 0.07))
        ]
    ),
    ring_faces(7, len(FULL)),
)
hoop("hall_kerb", "bone", hall, RX * 0.99, RZ * 0.99, 0.13, 0.055, 10)
hoop("hall_kerb", "bone_mid", hall, RX * 0.86, RZ * 0.86, 0.12, 0.028)
roof = hall + [0, 0, 0.0]
model.solid(
    "hall_core",
    "brick_dark",
    np.concatenate(
        [
            oval(roof + [0, 0, z], x, d, FULL, y)
            for x, d, y, z in (
                (0, 0, 0.05, -0.1),
                (0.52, 0.36, 0.05, -0.16),
                (0.56, 0.40, 1.0, -0.06),
                (0, 0, 1.0, -0.06),
            )
        ]
    ),
    ring_faces(4, len(FULL)),
)
SILL = np.interp(
    np.degrees(FULL), [0, 60, 90, 120, 160, 200, 250, 300, 360], [1.18, 1.14, 1.05, 0.92, 0.74, 0.82, 1.12, 1.2, 1.18]
)
eave = oval(roof, 0.67, 0.50, FULL, SILL)
model.solid(
    "hall_roof",
    "hide",
    np.concatenate(
        [
            oval(roof, 0.4, 0.3, FULL, SILL - 0.05),
            oval(roof, 0.65, 0.48, FULL, SILL - 0.05),
            oval(roof, 0.66, 0.49, FULL, SILL + 0.02),
        ]
        + [
            oval(roof + [0, 0, -0.03 * (1 - s)], 0.64 * s, 0.47 * s, FULL, SILL * s**2 + (1 - s**2) * 1.36 + 0.03)
            for s in (0.97, 0.9, 0.75, 0.55, 0.3)
        ]
        + [oval(roof, 0, 0, FULL, 1.39)]
    ),
    ring_faces(9, len(FULL)),
)
model.tube("hall_eave", "bone", eave + UP * 0.01, 0.05, 10, closed=True)
model.tube("hall_eave", "bone_mid", oval(roof, 0.67, 0.52, FULL, SILL - 0.09), 0.035, 8, closed=True)


def roof_point(angle, share):
    """A point on the roof's skin: 1 at the eave, 0 at the middle."""
    sill = np.interp(angle % 360, np.degrees(FULL), SILL, period=360)
    return oval(
        roof + [0, 0, -0.03 * (1 - share)],
        0.64 * share,
        0.47 * share,
        np.radians(angle),
        sill * share**2 + (1 - share**2) * 1.36 + 0.035,
    )


model.tube(
    "hall_seam",
    "brick_dark",
    [roof_point(172, s) for s in (0.97, 0.7, 0.4, 0.1)] + [roof_point(-32, s) for s in (0.3, 0.6, 0.95)],
    0.022,
    6,
)
model.tube("hall_seam", "brick_dark", [roof_point(172, 0.72), roof_point(155, 0.78), roof_point(140, 0.92)], 0.016, 6)
model.tube("hall_seam", "slate", [roof_point(-32, 0.05), roof_point(70, 0.45), roof_point(80, 0.93)], 0.014, 6)
gem = roof_point(8, 0.72)
model.ellipsoid("hall_gem", "bone", gem + UP * 0.03, (0.085, 0.06, 0.12), 8, smooth=False)
for degrees in (*range(-60, 60, 20), 72, *range(118, 230, 9), *range(235, 300, 16)):  # posts from kerb to eave
    a = np.radians(degrees)
    head = oval(roof, 0.67, 0.51, a, np.interp(degrees % 360, np.degrees(FULL), SILL, period=360) - 0.06)
    foot = oval(hall, RX * 0.93, RZ * 0.93, a, 0.1)
    thick = 0.05 if degrees == 72 else 0.026
    model.tube("hall_post", "bone" if degrees % 3 else "bone_mid", [foot, (foot + head) / 2, head], thick, 8)
for a, b in ((52, 28), (28, 50), (8, 30)):  # braces, right
    model.tube(
        "hall_brace",
        "bone_mid",
        [oval(hall, RX * 0.92, RZ * 0.92, np.radians(a), 0.2), oval(roof, 0.66, 0.5, np.radians(b), 1.05)],
        0.026,
        6,
    )
statue = at(250, 1410)
model.lathe(
    "hall_statue",
    "bone",
    statue,
    [(0, 0.07), (0.10, 0.07), (0.09, 0.18), (0.05, 0.26), (0.075, 0.33), (0.045, 0.40), (0, 0.42)],
    16,
)
model.loft(
    "hall_step",
    "bone",
    *(
        [hall + [x, y, z] for x, z in ((-0.27, 0.40), (0.20, 0.40), (0.20, 0.53), (-0.27, 0.53))]
        for y in (0.05, 0.17)
    ),
)
model.boulder("hall_knob", "bone", at(366, 1482), (0.125, 0.11, 0.10), seed=3)
model.ellipsoid("hall_bulge", "bone_mid", at(438, 1378, 0.24), (0.085, 0.22, 0.10), 10)
# crest along the back of the roof: a parapet, a scroll and knobs
back_angles = np.radians(np.arange(196, 312, 8))
model.tube("hall_crest", "bone_mid", oval(roof, 0.62, 0.47, back_angles, 1.32), 0.06, 8)
for i, a in enumerate(back_angles):
    top = oval(roof, 0.62, 0.47, a, 1.44 + 0.06 * (i % 2))
    model.tube(
        "hall_crest", "bone" if i % 2 else "bone_mid", [top - UP * 0.25, top - UP * 0.1, top], [0.034, 0.045, 0.03], 7
    )
    model.ellipsoid("hall_crest", "bone", top, 0.036, 5)
scroll = oval(roof, 0.60, 0.44, np.radians(272), 1.56)
model.ellipsoid("hall_scroll", "bone_mid", scroll, (0.13, 0.10, 0.06), 10)
a = np.linspace(0, 4 * np.pi, 40)
model.tube(
    "hall_scroll",
    "bone",
    scroll + np.stack([(0.03 + 0.0085 * a) * np.cos(a), (0.03 + 0.0085 * a) * np.sin(a) * 0.9, 0 * a + 0.05], 1),
    0.024,
    8,
)
for x, y, h in ((104, 1050, 1.5), (118, 1080, 1.35), (130, 1140, 1.15)):
    model.ellipsoid("hall_crest", "bone", at(x, y, h), (0.07, 0.05, 0.06), 7)
pipe(
    "hall_wire",
    "brick_dark",
    [(128, 1160, 1.0), (122, 1100, 1.25), (106, 1052, 1.5), (95, 1036, 1.6), (86, 1020, 1.72)],
    [0.05, 0.05, 0.045, 0.028, 0.008],
    6,
)
pipe(
    "hall_wire",
    "brick_dark",
    [(290, 994, 2.0), (326, 1014, 1.85), (350, 1012, 1.86), (374, 1022, 1.78), (384, 1062, 1.5), (388, 1100, 1.2)],
    [0.016, 0.022, 0.026, 0.024, 0.030, 0.045],
    8,
)
pipe("hall_wire", "brick_dark", [(326, 1014, 1.85), (330, 1040, 1.6), (334, 1066, 1.4)], 0.018, 6)
# its side turret with a tall thorn
side = at(84, 1240)
model.lathe(
    "hall_turret",
    "brick",
    side,
    [(0, 0), (0.15, 0), (0.12, 0.08), (0.115, 0.9), (0.155, 1.05), (0.155, 1.10), (0, 1.12)],
    24,
)
hoop("hall_turret", "bone", side, 0.15, 0.15, 1.08, 0.022)
model.lathe("hall_turret", "bone", side, [(0, 1.08), (0.125, 1.10), (0.10, 1.15), (0, 1.17)], 24)
ribs("hall_turret", "bone", side, 0.125, 0.125, np.linspace(0, 2 * np.pi, 9)[:-1], 0.1, 1.0, 0.026, 1.1)
pipe(
    "hall_thorn",
    "brick_dark",
    [(44, 1110, 1.12), (36, 1072, 1.4), (27, 1040, 1.65), (16, 1018, 1.8)],
    [0.035, 0.025, 0.018, 0.006],
    6,
)
pipe("hall_thorn", "bone_mid", [(100, 1262, 0.2), (78, 1260, 0.18), (50, 1256, 0.16)], [0.04, 0.05, 0.004], 6)

# --- the front track, the clock and the long right-hand track --------------------------------
bundle(
    "track_front",
    [
        (425, 1408, 0.15, 0.10),
        (500, 1402, 0.14, 0.095),
        (570, 1388, 0.14, 0.11),
        (650, 1384, 0.14, 0.115),
        (740, 1390, 0.13, 0.105),
        (810, 1402, 0.13, 0.10),
        (870, 1430, 0.12, 0.10),
    ],
    5,
)
clock = at(995, 1402)
CLOCK_X, CLOCK_Z = 0.595, 0.555  # half sizes of its rim
model.solid(
    "clock_base",
    "brick",
    np.concatenate(
        [
            oval(clock, CLOCK_X * s, CLOCK_Z * s, FULL, y)
            for s, y in ((0, 0), (1, 0), (1, 0.12), (0.85, 0.15), (0.80, 0.09), (0, 0.09))
        ]
    ),
    ring_faces(6, len(FULL)),
)
for spread, y, thick, material in (
    (0.965, 0.14, 0.036, "bone"),
    (0.89, 0.17, 0.030, "bone_mid"),
    (0.80, 0.14, 0.028, "bone"),
    (0.99, 0.05, 0.035, "bone_mid"),
):
    wobble = 1 + 0.012 * np.sin(7 * FULL + 10 * spread)
    model.tube(
        "clock_rim",
        material,
        oval(clock, CLOCK_X * spread * wobble, CLOCK_Z * spread * wobble, FULL, y),
        thick,
        6,
        closed=True,
    )
dial = clock + [0.03, 0, 0.0]
model.solid(
    "clock_dial",
    "team",
    np.concatenate(
        [
            oval(dial, 0.47 * s, 0.43 * s, FULL, y)
            for s, y in ((0, 0.08), (1, 0.08), (1, 0.12), (0.6, 0.145), (0, 0.155))
        ]
    ),
    ring_faces(5, len(FULL)),
)
for hand in (
    ((1012, 1355), (985, 1338), (955, 1330), (925, 1318), (905, 1330)),
    ((1012, 1355), (1040, 1335), (1065, 1318), (1090, 1305)),
    ((1012, 1355), (1060, 1368), (1100, 1378), (1118, 1392), (1108, 1412)),
    ((1012, 1355), (985, 1385), (950, 1408), (945, 1450)),
):
    pipe("clock_hand", "brick", [(x, y, 0.165) for x, y in hand], [0.034, 0.024, 0.022, 0.03], 8)
pipe("clock_hand", "bone", [(990, 1372, 0.19), (1012, 1356, 0.20), (1034, 1366, 0.19)], 0.02, 6)
pipe("clock_spike", "bone_mid", [(1010, 1490, 0.08), (1006, 1512, 0.05), (1000, 1527, 0.02)], [0.09, 0.045, 0.004], 8)
pipe(
    "clock_cuff",
    "bone",
    [(808, 1374, 0.18), (836, 1402, 0.18), (852, 1440, 0.14), (880, 1470, 0.07)],
    [0.05, 0.05, 0.05, 0.02],
    8,
)

bundle(
    "track_right",
    [
        (1432, 930, 0.18, 0.14),
        (1420, 990, 0.17, 0.18),
        (1362, 1056, 0.16, 0.175),
        (1286, 1130, 0.15, 0.165),
        (1226, 1205, 0.15, 0.14),
        (1190, 1275, 0.15, 0.115),
        (1166, 1330, 0.14, 0.105),
        (1168, 1385, 0.12, 0.095),
        (1180, 1428, 0.09, 0.07),
    ],
    6,
)
pipe("track_cap", "bone", [(1166, 1330, 0.2), (1172, 1385, 0.17), (1182, 1432, 0.06)], [0.05, 0.07, 0.05], 10)

# --- the right-hand hut, its beams and ladder ------------------------------------------------
lodge = at(1442, 914)
LODGE = 0.46  # height of its eave
drum("lodge_wall", "brick", lodge, [(0, 0), (0.33, 0), (0.33, 0.05), (0.30, 0.08), (0.30, LODGE), (0, LODGE)], 0.95)
drum(
    "lodge_roof",
    "slate",
    lodge,
    [
        (0, LODGE - 0.03),
        (0.345, LODGE - 0.03),
        (0.35, LODGE + 0.01),
        (0.31, LODGE + 0.04),
        (0.18, LODGE + 0.09),
        (0, LODGE + 0.11),
    ],
    0.92,
)
hoop("lodge_eave", "bone_mid", lodge, 0.345, 0.32, LODGE, 0.026)
ribs("lodge_rib", "bone_mid", lodge, 0.31, 0.295, np.linspace(0, 2 * np.pi, 15)[:-1], 0.02, LODGE, 0.026)
porch = at(1336, 926)
for low, high, half, material in (
    (0, 0.05, 0.155, "bone_mid"),
    (0.05, 0.56, 0.13, "brick_dark"),
    (0.56, 0.61, 0.145, "brick"),
):
    model.loft(
        "lodge_porch",
        material,
        *(
            [porch + [x * half, y, z * half * 1.1] for x, z in ((1, 1), (1, -1), (-1, -1), (-1, 1))]
            for y in (low, high)
        ),
    )
for x in (-1, 0, 1):
    model.tube("lodge_porch", "bone_mid", [porch + [x * 0.125, 0, 0.15], porch + [x * 0.125, 0.60, 0.15]], 0.024, 6)
pipe(
    "lodge_hood",
    "bone",
    [(1358, 802, 0.60), (1395, 830, 0.60), (1414, 880, 0.52), (1416, 930, 0.36), (1424, 985, 0.24)],
    [0.03, 0.04, 0.045, 0.05, 0.05],
    10,
)
BEAM = 0.62  # height of the two beams
pipe(
    "beam",
    "bone_mid",
    [(1124, 852, BEAM), (1150, 838, BEAM), (1200, 834, BEAM), (1250, 842, BEAM), (1300, 866, BEAM)],
    [0.045, 0.04, 0.036, 0.04, 0.045],
    8,
)
pipe(
    "beam",
    "bone_mid",
    [(1180, 886, BEAM), (1215, 876, BEAM), (1270, 872, BEAM), (1340, 882, BEAM)],
    [0.045, 0.036, 0.036, 0.04],
    8,
)
for x, y in ((1124, 852), (1180, 886)):
    model.ellipsoid("beam", "bone_mid", at(x, y, BEAM), 0.052, 7)
ladder = [
    [at(x, y, h) for x, y, h in side]
    for side in (
        ((1138, 862, BEAM - 0.03), (1138, 930, 0.3), (1131, 994, 0.02)),
        ((1192, 896, BEAM - 0.03), (1190, 960, 0.3), (1176, 1020, 0.02)),
    )
]
for rail in ladder:
    model.tube("ladder", "team", rail, 0.024, 6)
for t in (0.25, 0.5, 0.75, 1.0, 1.25, 1.5, 1.75):
    ends = [np.array([np.interp(t, range(3), np.array(rail)[:, k]) for k in range(3)]) for rail in ladder]
    model.tube("ladder", "team", ends, 0.016, 6)

# from that hut up to the tower
bundle(
    "track_tower",
    [
        (1392, 802, 0.24, 0.17),
        (1366, 750, 0.22, 0.19),
        (1345, 690, 0.20, 0.165),
        (1332, 640, 0.19, 0.15),
        (1330, 590, 0.18, 0.14),
        (1328, 560, 0.18, 0.12),
    ],
    6,
)

# --- small things on the infield -------------------------------------------------------------
pipe(
    "bench",
    "team",
    [(1052, 672, 0.20), (1075, 690, 0.20), (1110, 700, 0.20), (1164, 696, 0.20)],
    [0.03, 0.026, 0.028, 0.02],
    8,
)
for leg in (
    ((1068, 688, 0.18), (1064, 720, 0.08), (1066, 742, 0.01)),
    ((1064, 708, 0.12), (1036, 716, 0.08), (1020, 736, 0.01)),
    ((1150, 696, 0.18), (1156, 718, 0.08), (1160, 746, 0.01)),
    ((1154, 712, 0.12), (1172, 726, 0.08), (1188, 746, 0.01)),
):
    pipe("bench_leg", "brick", leg, [0.022, 0.018, 0.014], 6)
pipe("sign", "brick", [(908, 382, 0.02), (924, 372, 0.05), (940, 362, 0.02)], [0.02, 0.034, 0.014], 6)
pipe("sign", "brick", [(698, 888, 0.02), (724, 896, 0.05), (748, 878, 0.02)], [0.022, 0.034, 0.014], 6)
pipe("sign", "brick", [(724, 896, 0.04), (728, 916, 0.01)], [0.03, 0.010], 6)
model.ellipsoid("sign_light", "team", at(934, 440, 0.03), (0.062, 0.035, 0.07), 8)
model.tube("sign_light", "team", oval(at(729, 990), 0.075, 0.085, FULL[::2], 0.02), 0.024, 8, closed=True)

model.save(HERE / "racetrack1b0.glb")
