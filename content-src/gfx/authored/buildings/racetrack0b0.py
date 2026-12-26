#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Racetrack level 1 (racetrack0b0), modelled by hand from its HD sprite.

`at(x, y, height)` takes a pixel of the 512 px HD sprite enlarged to 1536 px, and a
height in map tiles, so a part moves by pointing at a new place in the art. Marks on a
surface (straps, stitches, cracks) are only pixels: `on(x, y)` finds the surface shown
there. The far side of the track and of the stands is invented. README.md beside this
file has the steps.

    python content-src/gfx/authored/buildings/racetrack0b0.py    # rewrites racetrack0b0.glb
"""

import sys
from pathlib import Path

import numpy as np
from scipy.spatial import Voronoi

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[3] / "tools/artwork"))
from building_mesh import Model, SpriteView, ring_faces, spline, unit  # noqa: E402

at = SpriteView(1536, tiles=4)
model = Model(
    "racetrack_level_1",
    {
        "clay": ((178, 124, 76), 0.85),
        "clay_light": ((206, 158, 106), 0.85),
        "clay_dark": ((116, 72, 42), 0.9),
        "crack": ((104, 62, 34), 0.95),
        "strap": ((66, 60, 58), 0.8),
        "strap_edge": ((62, 112, 38), 0.8),
        "ink": ((24, 20, 18), 0.6),
        "pebble": ((68, 66, 66), 0.8),
        "team": ((60, 205, 85), 0.3),
    },
)
UP = np.array([0.0, 1, 0])
VIEW = np.array([0, at.sin, at.cos])  # toward the viewer


# --- helpers ---------------------------------------------------------------------------------
def surface():
    return np.concatenate([t for pieces in model.parts.values() for t, _ in pieces])


def hit(points, direction, triangles):
    """Per point: where the line through it first meets the triangles coming down
    `direction`, and the normal there. Points that miss are NaN."""
    right = unit(np.cross([0, 0, 1] if abs(direction[1]) > 0.99 else UP, direction))
    rows = np.array([right, np.cross(direction, right), direction])
    a, b, c = np.moveaxis(triangles @ rows.T, 1, 0)
    normals = unit(np.cross(triangles[:, 1] - triangles[:, 0], triangles[:, 2] - triangles[:, 0]))
    area = (b[:, 0] - a[:, 0]) * (c[:, 1] - a[:, 1]) - (c[:, 0] - a[:, 0]) * (b[:, 1] - a[:, 1])
    ok = np.abs(area) > 1e-10
    a, b, c, area, normals = a[ok], b[ok], c[ok], area[ok], normals[ok]
    places, facing = np.full((len(points), 3), np.nan), np.full((len(points), 3), np.nan)
    for i, p in enumerate(np.asarray(points) @ rows.T):
        x, y = p[0] - a[:, 0], p[1] - a[:, 1]
        v = (x * (c[:, 1] - a[:, 1]) - (c[:, 0] - a[:, 0]) * y) / area
        w = ((b[:, 0] - a[:, 0]) * y - x * (b[:, 1] - a[:, 1])) / area
        inside = np.flatnonzero((v >= 0) & (w >= 0) & (v + w <= 1))
        if len(inside):
            depth = (a[:, 2] * (1 - v - w) + b[:, 2] * v + c[:, 2] * w)[inside]
            k = np.argmax(depth)
            places[i] = np.array([p[0], p[1], depth[k]]) @ rows
            facing[i] = normals[inside[k]]
    return places, facing


def on(pixels, triangles):
    """The visible surface at each pixel of the art, and its normal."""
    return hit(np.array([at(x, y) for x, y in pixels]), VIEW, triangles)


def mark(name, material, pixels, radius, triangles, steps=6, sides=6, lift=0.0, curve=True):
    """A flattened bar lying on the surface along a line of pixels."""
    path = spline(pixels, steps, closed=False) if curve else np.linspace(pixels[0], pixels[-1], steps)
    places, facing = on(path, triangles)
    good = np.isfinite(places[:, 0])
    start = np.flatnonzero(good)[0] if good.any() else 0
    for i in range(start + 1, len(path)):  # stop where the line falls off an edge to something behind
        good[i] &= good[i - 1] and np.linalg.norm(places[i] - places[i - 1]) < 0.16
    if good.sum() > 1:
        model.tube(name, material, places[good] + facing[good] * lift, radius, sides, flatten=facing[good])


def earth(name, vertices, faces):
    """A closed clay surface made of ring_faces quads: pale crown, dark foot."""
    model.solid(name, "clay", vertices, faces)
    triangles, normals = model.parts.pop((name, "clay"))[0]
    corners = np.asarray(vertices)[np.asarray(faces)]
    cross = np.cross(corners[:, 1] - corners[:, 0], corners[:, 2] - corners[:, 0])
    real = np.linalg.norm(cross, axis=1) > 1e-10  # the faces Model.add keeps
    middle = np.repeat(corners.mean(1).reshape(-1, 2, 3).mean(1), 2, 0)[real]
    slope = np.abs(np.repeat(unit(cross.reshape(-1, 2, 3).sum(1)), 2, 0))[real][:, 1]
    tone = np.full(len(middle), "clay", object)
    tone[middle[:, 1] < 0.05] = "clay_dark"
    tone[(slope > 0.88 + 0.06 * np.sin(middle[:, 0] * 9) * np.sin(middle[:, 2] * 11)) & (middle[:, 1] > 0.05)] = (
        "clay_light"
    )
    for one in dict.fromkeys(tone):
        model.parts.setdefault((name, str(one)), []).append((triangles[tone == one], normals[tone == one]))


def ridge(name, path, steps=8, around=20):
    """An earth bank along the ground. `path` lists (x, y of its middle on the ground,
    half width, height), the sizes in tiles; its ends are rounded off."""
    path = spline(path, steps, closed=False)
    middle = np.array([at(x, y) for x, y in path[:, :2]])
    along = unit(np.gradient(middle, axis=0))
    side = np.cross(UP, along)
    wide, high = np.maximum(path[:, 2], 0.004), np.maximum(path[:, 3], 0.004)
    turn = np.linspace(0, np.pi, around)
    across, rise = np.cos(turn) * (1 + 0.10 * (1 - np.sin(turn)) ** 3), np.sin(turn) ** 0.9
    rings = [middle[i] + across[:, None] * side[i] * wide[i] + rise[:, None] * UP * high[i] for i in range(len(path))]
    rings = [np.tile(middle[0], (around, 1)), *rings, np.tile(middle[-1], (around, 1))]
    earth(name, np.concatenate(rings), ring_faces(len(rings), around))


def hood(name, foot, crest, crown=0.2, rise=0.9, steps=20):
    """A steep earth mound: `foot` is its outline on the ground (pixels), `crest` the
    line of its top, (x, y on the ground below it, height), from the back forward,
    and `crown` how broad that top is (a share of the foot)."""
    outline = np.array([at(x, y) for x, y in spline(foot, 6)])
    crest = np.array([at(x, y, 0) + UP * h for x, y, h in crest])
    line = np.concatenate([np.linspace(a, b, 24) for a, b in zip(crest[:-1], crest[1:])])
    gap = np.linalg.norm((outline[:, None] - line[None])[:, :, [0, 2]], axis=2)
    weight = np.exp(-(gap - gap.min(1, keepdims=True)) / 0.06)
    target = (weight[:, :, None] * line).sum(1) / weight.sum(1, keepdims=True)
    target += (outline - target) * [crown, 0, crown]
    rings = []
    for t in np.linspace(0, np.pi / 2, steps):
        share = 1 - np.cos(t) + 0.05 * np.sin(4 * t)  # flared foot, round crown
        ring = outline + (target - outline) * [1, 0, 1] * share
        ring[:, 1] = target[:, 1] * np.sin(t) ** rise
        rings.append(ring)
    rings.append(np.tile(rings[-1].mean(0), (len(outline), 1)))
    earth(name, np.concatenate(rings), ring_faces(len(rings), len(outline)))


# --- the track -------------------------------------------------------------------------------
HUMP = 0.75  # height of the high bank at the back
ridge(
    "track_back",
    [
        (330, 400, 0.02, 0.05),
        (365, 385, 0.18, 0.28),
        (440, 370, 0.26, 0.34),
        (560, 318, 0.45, 0.50),
        (680, 292, 0.60, 0.72),
        (780, 278, 0.60, HUMP),
        (880, 284, 0.53, 0.68),
        (960, 300, 0.40, 0.52),
        (1050, 316, 0.28, 0.38),
        (1130, 335, 0.21, 0.29),
        (1210, 352, 0.15, 0.22),
        (1290, 378, 0.13, 0.21),
        (1360, 440, 0.125, 0.21),
        (1420, 540, 0.125, 0.21),
        (1460, 660, 0.13, 0.21),
        (1474, 780, 0.13, 0.21),
        (1460, 890, 0.12, 0.22),
        (1440, 980, 0.13, 0.23),
        (1425, 1020, 0.10, 0.18),
        (1415, 1035, 0.01, 0.02),
    ],
)
ridge(
    "track_collar",
    [  # round the top of the clock
        (1160, 1055, 0.03, 0.04),
        (1180, 1035, 0.09, 0.15),
        (1240, 1020, 0.11, 0.22),
        (1330, 1015, 0.12, 0.25),
        (1410, 1022, 0.14, 0.26),
        (1465, 1065, 0.12, 0.22),
        (1490, 1130, 0.10, 0.16),
        (1492, 1185, 0.085, 0.10),
        (1490, 1212, 0.02, 0.03),
    ],
)
ridge(
    "track_front",
    [
        (352, 1130, 0.13, 0.30),
        (358, 1200, 0.19, 0.36),
        (385, 1275, 0.24, 0.38),
        (470, 1345, 0.22, 0.35),
        (580, 1392, 0.18, 0.28),
        (690, 1432, 0.16, 0.24),
        (800, 1460, 0.17, 0.24),
        (900, 1456, 0.20, 0.27),
        (1000, 1428, 0.21, 0.29),
        (1090, 1398, 0.20, 0.28),
        (1170, 1384, 0.16, 0.24),
        (1260, 1378, 0.13, 0.19),
        (1330, 1360, 0.09, 0.13),
        (1364, 1350, 0.02, 0.04),
    ],
)
horn = spline(
    [at(1092, 1378, 0.12), at(1086, 1318, 0.32), at(1070, 1240, 0.55), at(1080, 1172, 0.72)], 8, closed=False
)
model.tube(
    "track_horn",
    "clay",
    horn,
    np.interp(np.arange(len(horn)), [0, 8, 16, 22, 24], [0.14, 0.15, 0.12, 0.08, 0.04]),
    18,
)
model.ellipsoid("track_horn", "clay", horn[-1], 0.034, 8)

# --- the stands: earthen hoods overlapping down the left side --------------------------------
hood(
    "stand_back",
    [
        (95, 668),
        (130, 690),
        (260, 680),
        (400, 672),
        (478, 668),
        (502, 640),
        (455, 570),
        (410, 480),
        (365, 410),
        (285, 385),
        (205, 420),
        (160, 500),
        (115, 590),
        (82, 640),
    ],
    [(285, 485, 0.98), (265, 550, 0.82)],
    0.1,
)
hood(
    "stand_middle",
    [
        (235, 1090),
        (400, 1100),
        (520, 1095),
        (545, 1042),
        (480, 960),
        (415, 860),
        (385, 780),
        (355, 700),
        (290, 675),
        (235, 710),
        (215, 830),
        (210, 960),
    ],
    [(290, 770, 0.84), (310, 910, 0.78)],
)
hood(
    "stand_left",
    [
        (35, 1098),
        (90, 1104),
        (180, 1104),
        (215, 1040),
        (225, 900),
        (225, 790),
        (212, 715),
        (165, 700),
        (112, 735),
        (80, 820),
        (56, 930),
        (30, 1010),
        (12, 1062),
    ],
    [(164, 780, 0.68), (145, 940, 0.55)],
)
hood(
    "stand_front",
    [
        (95, 1308),
        (180, 1312),
        (280, 1304),
        (400, 1300),
        (515, 1288),
        (580, 1245),
        (606, 1190),
        (545, 1130),
        (505, 1060),
        (450, 990),
        (390, 945),
        (330, 932),
        (265, 945),
        (205, 995),
        (165, 1070),
        (130, 1140),
        (85, 1205),
        (38, 1255),
        (55, 1288),
    ],
    [(330, 1045, 0.84), (310, 1130, 0.76)],
    0.26,
)

# --- the hoop on the infield -----------------------------------------------------------------
hoop = spline(
    [
        at(*p)
        for p in (
            (1015, 684, 0.05),
            (985, 672, 0.06),
            (946, 648, 0.12),
            (952, 612, 0.24),
            (976, 580, 0.35),
            (1012, 562, 0.43),
            (1052, 558, 0.46),
            (1092, 574, 0.42),
            (1122, 604, 0.35),
            (1142, 650, 0.22),
            (1155, 712, 0.10),
            (1140, 738, 0.06),
            (1112, 712, 0.05),
            (1097, 690, 0.05),
        )
    ],
    8,
    closed=False,
)
model.tube(
    "hoop",
    "clay",
    hoop,
    np.interp(
        np.linspace(0, 1, len(hoop)),
        [0, 0.12, 0.25, 0.5, 0.75, 0.85, 1],
        [0.06, 0.066, 0.066, 0.062, 0.066, 0.075, 0.05],
    ),
    14,
)

# --- crackled earth --------------------------------------------------------------------------
shell = surface()
rng = np.random.default_rng(5)
cells = np.array([(x, y) for x in range(0, 1560, 62) for y in range(0, 1560, 62)]) + rng.uniform(
    -22, 22, (26 * 26, 2)
)
diagram = Voronoi(cells)
corners, facing = on(diagram.vertices, shell)
half, half_facing = on(
    np.array(
        [diagram.vertices[[i, j]].mean(0) if min(i, j) >= 0 else (-999, -999) for i, j in diagram.ridge_vertices]
    ),
    shell,
)
for (i, j), middle, normal in zip(diagram.ridge_vertices, half, half_facing):
    if min(i, j) < 0 or not np.isfinite(corners[i, 0] + corners[j, 0] + middle[0]):
        continue
    if max(np.linalg.norm(middle - corners[i]), np.linalg.norm(middle - corners[j])) < 0.15 and normal @ VIEW > 0.3:
        model.tube(
            "crack",
            "crack",
            [corners[i], middle, corners[j]],
            [0.003, 0.0065, 0.003],
            4,
            flatten=np.array([facing[i], normal, facing[j]]),
        )

# --- straps over the high bank ---------------------------------------------------------------
for dark, edge in (
    (
        ((716, 40), (672, 90), (634, 160), (606, 240), (578, 330), (545, 420), (520, 462)),
        ((690, 38), (644, 92), (602, 160), (574, 240), (546, 330), (513, 410), (490, 446)),
    ),
    (
        ((912, 104), (938, 160), (948, 230), (930, 300), (885, 360), (820, 410), (760, 442)),
        ((912, 215), (900, 280), (856, 340), (800, 395), (730, 440), (660, 470), (618, 480)),
    ),
):
    mark("strap", "strap", dark, 0.056, shell, sides=10)
    mark("strap_edge", "strap_edge", edge, 0.026, shell, sides=8, lift=0.008)
    crown = on([dark[0]], shell)[0][0]
    fall = np.array([crown + [0, 1, -d] for d in np.linspace(0, 0.75, 14)])  # invented: down the far side
    places, normals = hit(fall, UP, shell)
    good = np.isfinite(places[:, 0]) & (places[:, 1] > 0.02)
    model.tube("strap", "strap", places[good], 0.056, 10, flatten=normals[good])

# --- lacing and ink on the stands ------------------------------------------------------------
for x, y in (
    (348, 342),
    (357, 380),
    (366, 418),
    (383, 458),
    (402, 498),
    (416, 535),
    (430, 568),
    (455, 600),
    (466, 628),
):
    mark(
        "lace",
        "ink",
        [(x - 15, y - 7), (x + 5, y - 9), (x + 12, y + 2), (x, y + 11), (x - 12, y + 7)],
        0.011,
        shell,
        4,
    )
mark("ink", "ink", [(318, 778), (332, 766), (346, 776), (340, 800), (346, 835), (350, 872), (334, 876)], 0.014, shell)
mark("ink", "ink", [(342, 812), (362, 808), (384, 806)], 0.010, shell)
mark("ink", "ink", [(246, 735), (258, 728), (268, 712)], 0.010, shell)
for x, y, size, seed in (
    (406, 1070, 0.075, 1),
    (463, 1065, 0.06, 2),
    (503, 1097, 0.062, 3),
    (459, 1134, 0.075, 4),
    (498, 1174, 0.078, 5),
    (552, 1162, 0.05, 6),
):
    place = on([(x, y)], shell)[0][0]
    if np.isfinite(place[0]):
        model.boulder("pebble", "pebble", place - UP * size * 0.45, np.array([1, 0.8, 0.9]) * size, seed)

# --- the clock -------------------------------------------------------------------------------
clock = at(1295, 1192)
FACE = 0.17  # height of its dial
turn = np.linspace(0, 2 * np.pi, 64, endpoint=False)
rings = [
    np.stack([np.cos(turn) * r * 0.415, 0 * turn + y, np.sin(turn) * r * 0.365], 1) + clock
    for r, y in (
        (0, 0),
        (0.97, 0),
        (1, 0.04),
        (1, FACE - 0.05),
        (0.97, FACE - 0.015),
        (0.92, FACE),
        (0.6, FACE + 0.02),
        (0.3, FACE + 0.027),
        (0, FACE + 0.03),
    )
]
model.solid("clock", "team", np.concatenate(rings), ring_faces(len(rings), 64))
dial = surface()[-1200:]
for hand in (
    ((1186, 1126), (1172, 1112), (1190, 1092), (1228, 1090), (1262, 1108), (1276, 1140), (1266, 1150)),
    ((1398, 1112), (1384, 1100), (1396, 1084), (1360, 1092), (1330, 1116), (1312, 1146), (1330, 1152)),
    ((1190, 1240), (1196, 1212), (1218, 1190), (1250, 1172), (1272, 1180), (1262, 1192)),
    ((1424, 1236), (1424, 1206), (1396, 1172), (1350, 1154), (1326, 1160), (1330, 1186)),
):
    mark("clock_hand", "ink", hand, 0.017, dial, sides=8, lift=0.006)
for x, y in ((1186, 1122), (1396, 1108), (1190, 1238), (1422, 1236), (1297, 1170)):
    model.ellipsoid("clock_hand", "ink", on([(x, y)], dial)[0][0], 0.026, 8)

# --- the painted signs on the infield --------------------------------------------------------
a = np.linspace(0, 2 * np.pi, 32, endpoint=False)
model.tube(
    "sign_ring",
    "team",
    at(655, 872, 0.02) + np.stack([0.058 * np.cos(a) + 0.012 * np.sin(a), 0 * a, -0.075 * np.sin(a)], 1),
    0.022,
    8,
    closed=True,
)
model.tube(
    "sign_tick",
    "ink",
    spline([at(650, 752, 0.02), at(664, 768, 0.02), at(684, 750, 0.02)], 5, closed=False),
    0.026,
    8,
)

model.save(HERE / "racetrack0b0.glb")
