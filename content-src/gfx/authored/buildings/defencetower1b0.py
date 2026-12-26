#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Defence tower level 2 (defencetower1b0), modelled by hand from its HD sprite.

A flared stone tower with a hollow top and three tall team-coloured banners standing
across its rim. `at(x, y, height)` takes a pixel of the 256 px wide HD sprite enlarged to
768 px, and a height in map tiles. The back is invented: the sprite does not show it.
README.md beside this file has the steps.

    python content-src/gfx/authored/buildings/defencetower1b0.py    # rewrites defencetower1b0.glb
"""
import sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[3] / "tools/artwork"))
from building_mesh import Model, SpriteView, ring_faces, spline, unit  # noqa: E402

at = SpriteView(768, tiles=2)
model = Model("defence_tower_level_2", {
    "stone_light": ((232, 210, 190), 0.75),
    "stone_mid": ((212, 188, 170), 0.8),
    "stone_dark": ((160, 136, 124), 0.85),
    "floor": ((150, 132, 124), 0.9),
    "crack": ((142, 62, 48), 0.9),
    "team": ((60, 205, 85), 0.3),
    "glass_edge": ((176, 226, 184), 0.3),
})
TILE = 384  # pixels a tile
TOWARD = np.array([0, at.sin, at.cos])  # toward the viewer: moving along it keeps the pixel

# --- tower --------------------------------------------------------------------------------
RIM = 1.71    # the rim's centre is drawn 333 px above the base's: 333 / 384 / cos 59.6
FLOOR = 1.46  # the floor of the hollow top
foot, top = at(346, 965), at(337, 632, RIM)
AROUND = 120
OUTSIDE = [(174, 0), (181, 0.05), (182, 0.3), (187, 0.55), (194, 0.8), (208, 0.98), (238, 1.18), (268, 1.36), (276, 1.42)]
LIP = [(276, 1.42), (293, 1.45), (299, 1.52), (299, 1.62), (293, 1.68), (280, RIM), (250, RIM), (238, 1.69), (232, 1.64)]
INSIDE = [(232, 1.64), (226, 1.52), (218, FLOOR), (120, FLOOR - 0.01), (0, FLOOR - 0.015)]
turn = np.linspace(0, 2 * np.pi, AROUND, endpoint=False)


def axis(height):
    """The tower's centre line leans a little."""
    return foot + (top - foot) * (height / RIM)


def rings(profile):
    return np.concatenate([axis(h) + np.stack([np.cos(turn), 0 * turn, np.sin(turn)], 1) * r / TILE for r, h in profile])


def turned(name, material, profile):
    """An open surface of revolution, listed from the foot outside to the middle inside."""
    vertices, faces = rings(profile), np.array(ring_faces(len(profile), AROUND))
    model.add(name, material, vertices, faces)


turned("wall", "stone_mid", OUTSIDE)
turned("floor", "floor", INSIDE)
turned("rim", "stone_light", LIP)
[(triangles, normals)] = model.parts.pop(("rim", "stone_light"))
offset = triangles.mean(1) - axis(RIM)
BLOCKS = 20  # the rim is laid in blocks of two tones
block = np.floor(np.arctan2(offset[:, 2], offset[:, 0]) / (2 * np.pi) * BLOCKS).astype(int) % BLOCKS
pale = np.isin(block, [0, 2, 3, 5, 7, 8, 10, 12, 13, 15, 17, 18])
model.parts[("rim", "stone_light")] = [(triangles[pale], normals[pale])]
model.parts[("rim", "stone_mid")] = [(triangles[~pale], normals[~pale])]


def reach(height):
    """The wall's radius at a height."""
    radii, heights = np.array(OUTSIDE + LIP[1:6]).T
    return np.interp(height, heights, radii) / TILE


def around(degrees, height, out=0.0):
    """A point on the outer wall; 0 degrees is right, 90 faces the viewer."""
    a = np.radians(degrees)
    return axis(height) + (reach(height) + out) * np.array([np.cos(a), 0, np.sin(a)])


def ribbon(name, material, start, end, low, high, width, out=0.0):
    """A raised band winding round the wall."""
    angles = np.linspace(start, end, int(abs(end - start) / 4) + 2)
    path = np.array([around(a, h, out) for a, h in zip(angles, np.linspace(low, high, len(angles)))])
    away = path - np.array([axis(p[1]) for p in path])
    girth = width * np.minimum(1, np.minimum(np.arange(len(path)), np.arange(len(path))[::-1]) / 6 + 0.15)
    model.tube(name, material, path, girth, 10, flatten=away)


ribbon("winding", "stone_light", 200, -190, 0.36, 0.90, 0.095, -0.012)
ribbon("winding", "stone_light", 215, -150, 0.09, 0.19, 0.085, -0.012)
ribbon("winding", "stone_dark", 170, -175, 1.12, 1.20, 0.05)

# --- red cracks ------------------------------------------------------------------------------


def seen(x, y):
    """The first surface under a pixel: the outer wall, the rim or the hollow."""
    for height in np.arange(RIM, 0, -0.004):
        point = at(x, y, height)
        away = np.hypot(*(point - axis(height))[[0, 2]])
        if height > 1.64 and 238 / TILE < away < reach(height) or height < 1.64 and 230 / TILE < away < reach(height):
            return point
        if height <= FLOOR and away <= 230 / TILE:
            return point
    return at(x, y)


def crack(width, *pixels):
    path = spline([seen(*p) for p in pixels], 4, closed=False) + TOWARD * 0.002
    model.tube("crack", "crack", path, np.linspace(width, width * 0.5, len(path)) / TILE, 5)


# across the floor
crack(3.5, (246, 645), (330, 622), (430, 612), (535, 575))
crack(3.5, (246, 697), (310, 692), (362, 714), (450, 690), (570, 655))
crack(3, (465, 605), (452, 640), (440, 678))
crack(2.5, (362, 714), (366, 760), (400, 795), (430, 835))
crack(2.5, (400, 795), (360, 815), (330, 835))
crack(2.5, (400, 795), (440, 775), (478, 730), (450, 692))
crack(2.5, (300, 560), (360, 580), (430, 575), (500, 555))
crack(2.5, (430, 720), (380, 750), (372, 780))
# over the rim and down the outer wall
for degrees in range(0, 360, 360 // BLOCKS):  # the joints between the rim's blocks
    inner = np.array([np.cos(np.radians(degrees)), 0, np.sin(np.radians(degrees))])
    path = [around(degrees, h, 0.001) for h in (1.44, 1.52, 1.62, 1.68)]
    path += [axis(h) + inner * r / TILE for r, h in ((280, RIM), (250, RIM), (238, 1.69), (232, 1.64), (226, 1.52))]
    model.tube("crack", "crack", spline(path, 4, closed=False), 0.0075, 5)
rng = np.random.default_rng(8)
for i in range(11):  # long cracks wandering up the wall, passing under the windings
    a = i * 360 / 11 + rng.uniform(-9, 9)
    heights = np.linspace(rng.uniform(0, 0.25), rng.uniform(1.1, 1.42), 9)
    angles = a + np.cumsum(rng.uniform(-9, 9, 9))
    model.tube("crack", "crack", spline([around(*p) for p in zip(angles, heights)], 5, closed=False), 0.0065, 5)
    k = int(rng.integers(3, 7))  # a side branch
    branch = [around(angles[k] + t * 26, heights[k] + t * rng.uniform(0.05, 0.16)) for t in (0, 0.3, 0.7, 1)]
    model.tube("crack", "crack", spline(branch, 5, closed=False), 0.005, 5)
for start, end, low, high in ((180, -170, 0.27, 0.33), (190, -165, 0.0, 0.08), (175, -180, 1.03, 1.10),
                              (175, -180, 1.42, 1.43)):
    angles = np.linspace(start, end, 90)
    path = [around(a, h + 0.012 * np.sin(a / 9), 0.001) for a, h in zip(angles, np.linspace(low + 0.02, high + 0.02, 90))]
    model.tube("crack", "crack", path, 0.009, 5)

# --- banners ---------------------------------------------------------------------------------------


def banner(stand, along, thick, outline, pieces):
    """A thick upright glass slab. `stand` is a point under it at rim height, `along` its
    direction on the ground, `outline` its drawn face in pixels, traced on that upright plane.
    `pieces` cuts the outline into convex parts."""
    along = unit(np.array([along[0], 0, along[1]], float))
    back = np.array([along[2], 0, -along[0]])  # the slab's thickness, away from the viewer
    back = back if back[2] < 0 else -back

    def on_plane(x, y):
        ground = at(x, y, 0)
        run = (ground[0] - stand[0]) / along[0]
        z = stand[2] + along[2] * run
        return np.array([ground[0], (z - ground[2]) * at.sin / at.cos, z])

    face = np.array([on_plane(*p) for p in outline])
    for piece in pieces:
        model.loft("banner", "team", face[list(piece)] + back * thick, face[list(piece)])
    for side in (0, thick):
        model.tube("banner_edge", "glass_edge", face + back * side, 0.0065, 5, closed=True, smooth=False)


# back left: across the rim, its inner end toward the viewer
banner(at(150, 462, RIM), (186, 189), 0.115,
       [(72, 45), (162, 170), (178, 520), (150, 500), (112, 475), (76, 430), (77, 322), (105, 280), (62, 230), (50, 85)],
       [(0, 1, 7, 8, 9), (1, 2, 3, 4, 5, 6, 7)])
# right: across the rim, its inner end down in the hollow and its outer point hanging outside
banner(at(595, 575, RIM), (1, -0.25), 0.06,
       [(557, 228), (680, 136), (745, 185), (738, 342), (696, 374), (734, 405), (726, 588), (642, 686), (575, 640),
        (546, 632)],
       [(0, 1, 2, 3, 4), (0, 4, 8, 9), (4, 5, 6, 7, 8)])
# front left: hangs outside the rim
banner(at(225, 845, RIM), (1, -0.35), 0.07,
       [(122, 507), (240, 575), (248, 832), (216, 862), (216, 943), (112, 943), (98, 800), (130, 742), (78, 712), (66, 578)],
       [(0, 1, 7, 8, 9), (1, 2, 3, 7), (3, 4, 5, 6, 7)])

model.save(HERE / "defencetower1b0.glb")
