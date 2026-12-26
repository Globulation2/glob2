#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Inn level 3 (inn2b0), modelled by hand from its HD sprite.

A brewery of domed vessels linked by an open ring of pipes: a glazed drum at the back left,
a big tank with a tall chimney and a round tank with a thin one at the back right, a low
glazed dome and a petalled dish on the open floor, and a grey still at the front.

`at(x, y, height)` takes a pixel of the 384 px HD sprite enlarged to 1536 px, and a
height in map tiles, so a part moves by pointing at a new place in the art. The back
is invented: the sprite does not show it. README.md beside this file has the steps.

    python content-src/gfx/authored/buildings/inn2b0.py    # rewrites inn2b0.glb
"""
import sys
from pathlib import Path

import numpy as np
from scipy.spatial import Delaunay

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[3] / "tools/artwork"))
from building_mesh import Model, SpriteView, ring_faces, spline, unit  # noqa: E402

PIXELS = 512  # enlarged sprite pixels in a tile
at = SpriteView(1536, tiles=3)
model = Model("inn_level_3", {
    "gold": ((184, 152, 84), 0.5),
    "gold_dark": ((134, 104, 46), 0.6),
    "silver": ((206, 206, 216), 0.35),
    "steel": ((160, 160, 164), 0.5),
    "steel_dark": ((98, 98, 102), 0.6),
    "iron": ((56, 56, 62), 0.7),
    "black": ((24, 24, 28), 0.8),
    "team": ((60, 205, 85), 0.25),
})
UP = np.array([0.0, 1, 0])


# --- houses: an oval outline that narrows with height, with parts traced onto its surface -----------
class House:
    """`profile` is [(height, fraction of the full radii)]; `ground` is the middle of the floor."""

    def __init__(self, ground, radii, profile):
        self.ground, self.radii = ground, np.array([radii[0], 1, radii[1]])
        self.curve = spline(profile, 3, closed=False)
        self.curve[:, 0] = np.maximum.accumulate(self.curve[:, 0])
        self.top = self.curve[-1, 0]

    def outside(self, points):
        """Negative inside the house, positive outside."""
        local = (points - self.ground) / self.radii
        across = np.hypot(local[..., 0], local[..., 2]) - np.interp(local[..., 1], *self.curve.T)
        return np.maximum(across, (local[..., 1] - self.top) * 4)

    def normal(self, points):
        step = np.eye(3) * 1e-3
        return unit(np.stack([self.outside(points + s) - self.outside(points - s) for s in step], -1))

    def seen(self, x, y):
        """The surface point under a sprite pixel (the nearest one, if the pixel misses the house)."""
        height = np.linspace(self.top + 0.01, 0, 1500) + self.ground[1]
        ray = np.array([at(x, y, h) for h in (height[0], height[-1])])
        ray = ray[0] + (ray[1] - ray[0]) * np.linspace(0, 1, len(height))[:, None]
        gap = self.outside(ray)
        inside = np.flatnonzero(gap < 0)
        return ray[inside[0] if len(inside) else gap.argmin()]

    def around(self, angle, height):
        """The surface point at a bearing (0 right, pi / 2 toward the viewer) and height."""
        reach = np.interp(height, *self.curve.T)
        return self.ground + self.radii * [np.cos(angle) * reach, height, np.sin(angle) * reach]

    def body(self, name, material, sides=48):
        angle = np.linspace(0, 2 * np.pi, sides, endpoint=False)
        rings = [[self.around(a, h) for a in angle] for h in self.curve[:, 0]]
        rings = [np.tile(self.ground, (sides, 1)), *rings]
        model.solid(name, material, np.concatenate(rings), ring_faces(len(rings), sides))

    def rib(self, material, points, radius=0.016, sink=0.0, bare=False):
        """A bar over the surface, through sprite pixels or, if `bare`, (bearing, height) points."""
        points = spline(points, 3, closed=False)
        path = np.array([self.around(*p) if bare else self.seen(*p) for p in points])
        path[1:-1] = (path[:-2] + 2 * path[1:-1] + path[2:]) / 4
        normal = self.normal(path)
        model.tube("rib", material, path - normal * sink, radius, 6)

    def belt(self, material, height, radius):
        """A hoop all round at a height."""
        path = [self.around(a, height) for a in np.linspace(0, 2 * np.pi, 40, endpoint=False)]
        model.tube("belt", material, path, radius, 6, closed=True)

    def porthole(self, x, y, size):
        """A round iron window on the surface under a sprite pixel."""
        middle = self.seen(x, y)
        face = self.normal(middle)
        side = unit(np.cross(UP, face))
        rise = np.cross(face, side)
        turn = np.linspace(0, 2 * np.pi, 24, endpoint=False)
        ring = np.cos(turn)[:, None] * side + np.sin(turn)[:, None] * rise
        rings = [middle + face * d + ring * size * r for d, r in ((-0.05, 1.1), (0.012, 1.08), (0.03, 0.95),
                                                                  (0.012, 0.8))]
        model.solid("porthole", "steel_dark", np.concatenate([*rings, np.tile(middle + face * 0.012, (24, 1))]),
                    ring_faces(5, 24))
        for u, v, r in ((-0.3, 0.2, 0.34), (0.3, 0.1, 0.3), (0, -0.4, 0.3)):
            model.ellipsoid("porthole_works", "steel", middle + (side * u + rise * v) * size + face * 0.012, size * r,
                            6, smooth=False)

    def panel(self, name, material, outline, lift=0.012, smooth=True):
        """A raised plate whose outline is traced in sprite pixels."""
        outline = spline(outline, 4) if smooth else np.array(outline, float)
        low, high = outline.min(0), outline.max(0)
        step = max(8.0, (high - low).max() / 8)
        grid = np.stack(np.meshgrid(*(np.arange(a + step / 2, b, step) for a, b in zip(low, high))), -1).reshape(-1, 2)
        points = np.vstack([outline, grid[inside_of(grid, outline, step * 0.35)]])
        faces = Delaunay(points).simplices
        faces = faces[inside_of(points[faces].mean(1), outline)]
        surface = np.array([self.seen(*p) for p in points])
        self.plate(name, material, surface, faces, len(outline), lift)

    def tile(self, name, material, left, right, low, high, lift=0.012, taper=1.0):
        """A raised plate between two bearings and two heights, for the sides the sprite hides."""
        rows, columns = 7, 6
        middle, points = (left + right) / 2, []
        for v in np.linspace(0, 1, rows):
            half = (right - left) / 2 * (1 + (taper - 1) * v) * (1 - 0.35 * abs(2 * v - 1) ** 6)
            points += [self.around(middle + half * u, low + (high - low) * v) for u in np.linspace(-1, 1, columns)]
        index = np.arange(rows * columns).reshape(rows, columns)
        edge = [*index[0], *index[1:, -1], *index[-1, -2::-1], *index[-2:0, 0]]
        order = np.array(edge + [i for i in index.ravel() if i not in edge])
        place = np.argsort(order)
        cells = [(index[j, i], index[j, i + 1], index[j + 1, i], index[j + 1, i + 1])
                 for j in range(rows - 1) for i in range(columns - 1)]
        faces = place[np.array([f for a, b, c, d in cells for f in ((a, b, c), (b, d, c))])]
        self.plate(name, material, np.array(points)[order], faces, len(edge), lift)

    def plate(self, name, material, surface, faces, edge, lift):
        """A thick sheet over surface points, the first `edge` of which run round its border."""
        normal = self.normal(surface)
        a, b, c = np.moveaxis(surface[faces], 1, 0)
        if (np.cross(b - a, c - a) * normal[faces[:, 0]]).sum() < 0:
            faces = faces[:, ::-1]
        top, foot = surface + normal * lift, surface[:edge] - normal[:edge] * 0.012
        bevel = top[:edge] - normal[:edge] * lift * 0.4
        middle = top.mean(0)
        top[:edge] += unit(middle - top[:edge]) * lift * 0.35
        model.add(name, material, top, faces)
        rim = np.concatenate([top[:edge], bevel, foot])
        skirt = np.array(ring_faces(3, edge))
        a, b, c = np.moveaxis(rim[skirt], 1, 0)
        if (np.cross(b - a, c - a) * (a - middle)).sum() < 0:
            skirt = skirt[:, ::-1]
        model.add(name, material, rim, skirt)


def inside_of(points, outline, margin=0.0):
    """Which points lie inside a closed outline, at least `margin` from it."""
    a, b = outline, np.roll(outline, -1, 0)
    x, y = points[:, 0, None], points[:, 1, None]
    crossing = (a[:, 1] > y) != (b[:, 1] > y)
    reach = a[:, 0] + (y - a[:, 1]) / np.where(b[:, 1] == a[:, 1], 1e-9, b[:, 1] - a[:, 1]) * (b[:, 0] - a[:, 0])
    within = (crossing & (x < reach)).sum(1) % 2 == 1
    return within & (np.linalg.norm(points[:, None] - outline[None], axis=2).min(1) >= margin)


# --- pipes ---------------------------------------------------------------------------------
class Pipe:
    """A bar through (x, y, half-width, height of its middle) sprite points."""

    def __init__(self, points, steps=6):
        rows = np.array(spline([[*at(x, y, h), half / PIXELS] for x, y, half, h in points], steps, closed=False))
        self.path, self.radius = rows[:, :3], rows[:, 3]
        along = unit(np.gradient(self.path, axis=0))
        self.side = unit(np.cross(along, UP + abs(along[:, [1]]) * [0.0, 0, 1]))
        self.up = np.cross(self.side, along)

    def point(self, where, angle, swell=1.0):
        """Surface point at a fraction of the length; angle 0 is the right side, pi / 2 the top."""
        j, count = np.asarray(where) * (len(self.path) - 1), np.arange(len(self.path))
        path, side, up = (np.stack([np.interp(j, count, v[:, k]) for k in range(3)], -1)
                          for v in (self.path, self.side, self.up))
        radius = (np.interp(j, count, self.radius) * swell)[..., None]
        angle = np.asarray(angle)[..., None]
        return path + radius * (np.cos(angle) * side + np.sin(angle) * up)

    def draw(self, material):
        model.tube("pipe", material, self.path, self.radius, 14)

    def strip(self, material, start, end, low, high, twist=0.0, lift=0.14):
        """A raised plate with rounded ends along the pipe, between two angles."""
        columns, rows = 14, 5
        t = np.linspace(0, 1, columns)
        half = (high - low) / 2 * np.sqrt(np.clip(1 - abs(2 * t - 1) ** 5, 0.02, 1))
        middle = (low + high) / 2 + twist * (t - 0.5)
        across = np.linspace(-1, 1, rows)
        where = np.repeat((start + (end - start) * t)[:, None], rows, 1)
        angle = middle[:, None] + half[:, None] * across
        swell = 1 + lift * np.sqrt(np.clip(1 - across**6, 0, 1))
        sheet = self.point(where, angle, np.broadcast_to(swell, where.shape))
        below = self.point(where, angle, np.full(where.shape, 0.9))
        ring = [np.concatenate([sheet[i], below[i][::-1]]) for i in range(columns)]
        caps = [np.tile(r.mean(0), (2 * rows, 1)) for r in (ring[0], ring[-1])]
        rings = [caps[0], *ring, caps[1]]
        model.solid("pipe_plate", material, np.concatenate(rings), ring_faces(len(rings), 2 * rows))

    def collar(self, material, where, swell=1.12, thick=0.016):
        angle = np.linspace(0, 2 * np.pi, 18, endpoint=False)
        ring = self.point(np.full(18, where), angle, np.full(18, swell))
        model.tube("collar", material, ring, thick, 6, closed=True)

    def rail(self, material, start, end, low, high, radius=0.012, bend=0.0):
        t = np.linspace(0, 1, 16)
        path = self.point(start + (end - start) * t, low + (high - low) * t + bend * np.sin(np.pi * t), np.full(16, 1.04))
        model.tube("rail", material, path, radius, 6)


# --- glazed drum, back left ----------------------------------------------------------------------
RIM = 0.60  # height of its wall
drum = House(at(405, 664), (0.425, 0.33), [(0, 1.0), (0.03, 1.0), (0.05, 0.97), (0.30, 0.97), (0.55, 0.98), (RIM, 0.97),
                                           (RIM, 0)])
drum.body("drum", "steel")
for height, radius, material in ((0.035, 0.030, "iron"), (0.09, 0.012, "steel_dark"), (0.50, 0.022, "steel_dark"),
                                 (0.575, 0.030, "steel_dark")):
    drum.belt(material, height, radius)
drum.panel("drum_panel", "gold", [(441, 703), (505, 690), (574, 656), (580, 738), (520, 772), (442, 788)], 0.014, False)
drum.panel("drum_panel", "steel_dark", [(225, 690), (272, 706), (282, 775), (236, 752)], 0.012, False)
drum.panel("drum_panel", "silver", [(388, 700), (432, 704), (434, 790), (390, 794)], 0.012, False)
drum.panel("drum_hatch", "steel_dark", [(306, 665), (342, 672), (352, 720), (312, 712)], 0.02, False)
drum.panel("drum_hatch", "steel_dark", [(362, 704), (396, 707), (396, 758), (364, 760)], 0.03, False)
drum.panel("drum_hatch", "silver", [(312, 726), (346, 732), (350, 762), (316, 758)], 0.03, False)
for line in (((282, 640), (290, 705), (306, 798)), ((344, 650), (358, 730), (374, 806))):
    drum.rib("black", line, 0.014)
for k, a in enumerate(np.linspace(np.pi * 1.04, np.pi * 1.96, 8)):  # the hidden back
    drum.rib("steel_dark", [(a, 0.06), (a, 0.3), (a, 0.5)], 0.016, bare=True)
    if k < 7:
        drum.tile("drum_panel", "gold" if k % 3 == 1 else "silver" if k % 3 else "steel_dark", a + 0.07, a + 0.34, 0.14,
                  0.45)
glazing = House(at(395, 509, RIM), (0.41, 0.33), [(0, 1), (0.03, 0.995), (0.09, 0.93), (0.16, 0.77), (0.21, 0.58),
                                                  (0.25, 0.33),
                                                  (0.262, 0)])
glazing.body("glazing", "gold_dark")
for outline in (((196, 495), (240, 418), (305, 405), (350, 430), (342, 478), (285, 535), (230, 588), (206, 558)),
                ((240, 604), (300, 538), (370, 492), (425, 490), (455, 522), (500, 612), (440, 645), (340, 640)),
                ((446, 462), (472, 430), (560, 426), (596, 460), (602, 520), (575, 570), (535, 602), (490, 530))):
    glazing.panel("glass", "team", outline, 0.016)
for first, last in ((1.25, 1.73), (1.04, 1.20), (1.79, 1.95)):
    glazing.tile("glass", "team", np.pi * first, np.pi * last, 0.03, 0.238, 0.016, 0.70)
model.ellipsoid("glass_boss", "gold", glazing.seen(395, 458), (0.055, 0.02, 0.05), 8)

# --- tank with the tall chimney, back right ----------------------------------------------------------
tank = House(at(1060, 588), (0.408, 0.305), [(0, 0.90), (0.05, 0.96), (0.12, 1), (0.21, 1), (0.31, 0.92), (0.41, 0.78),
                                             (0.48, 0.68),
                                              (0.52, 0.62), (0.57, 0.50), (0.62, 0.38), (0.68, 0.29), (0.69, 0)])
tank.body("tank", "gold")
tank.belt("iron", 0.475, 0.026)
tank.belt("steel_dark", 0.495, 0.016)
tank.belt("gold_dark", 0.03, 0.022)
for line in (((1048, 410), (1034, 458), (995, 496)), ((1116, 412), (1122, 458), (1160, 496)),
             ((918, 506), (888, 530), (882, 572)),
             ((1018, 656), (1060, 657), (1108, 659)), ((1108, 582), (1118, 602), (1130, 622)),
             ((1230, 524), (1240, 540), (1250, 556))):
    tank.rib("iron", line, 0.027)
    tank.rib("silver", line, 0.018, -0.012)
for k, a in enumerate(np.linspace(np.pi * 1.1, np.pi * 1.9, 6)):  # the hidden back
    tank.rib("iron", [(a, 0.12), (a, 0.28), (a, 0.42)], 0.024, bare=True)
    tank.rib("silver", [(a, 0.14), (a, 0.28), (a, 0.40)], 0.016, -0.012, True)
tank.porthole(930, 600, 0.082)

CHIMNEY = 1.77  # height of the tall chimney's top
chimney = at(1080, 580)
rings, facets = [], 8
for height, x, half in ((0.55, 1080, 66), (0.80, 1081, 58), (1.13, 1086, 55), (1.48, 1092, 51), (1.63, 1096, 50),
                        (1.64, 1096, 53),
                        (1.70, 1096, 53), (CHIMNEY, 1097, 41)):
    turn = np.linspace(0, 2 * np.pi, facets, endpoint=False) + np.pi / 8
    centre = at(x, 580) + UP * height
    rings.append(centre + half / PIXELS / np.cos(np.pi / 8) * np.stack([np.cos(turn), 0 * turn, np.sin(turn)], 1))
for low, high in zip(rings, rings[1:]):
    model.loft("chimney", "gold", low, high)
model.tube("chimney_band", "gold_dark", rings[4], 0.010, 6, closed=True)
top = at(1097, 580) + UP * CHIMNEY
model.lathe("flue", "black", top, [(0, 0), (0.055, 0), (0.055, 0.006), (0, 0.006)], 12)
for x, z, half, height, material in ((-0.036, 0.02, 0.029, 0.31, "silver"),
                                     (0.040, 0.0, 0.020, 0.31, "steel_dark")):  # two prongs
    foot = top + [x, -0.02, z]
    model.lathe("prong", material, foot, [(0, 0), (half, 0), (half, height * 0.82), (0.004, height), (0, height)], 6)
model.lathe("prong_foot", "steel", top + [0.05, -0.01, 0.01], [(0, 0), (0.036, 0), (0.034, 0.05), (0.018, 0.09),
                                                               (0, 0.09)], 8)

# --- round tank with the thin chimney ------------------------------------------------------------------
ball = House(at(1280, 788), (0.35, 0.285), [(0, 0.40), (0.02, 0.58), (0.06, 0.74), (0.13, 0.90), (0.22, 0.985),
                                            (0.31, 1), (0.40, 0.95),
                                            (0.49, 0.80), (0.56, 0.60), (0.60, 0.40), (0.62, 0)])
ball.body("ball", "gold")
for line in (((1186, 592), (1224, 600), (1262, 642), (1300, 664), (1340, 654), (1362, 616), (1408, 606)),
             ((1346, 656), (1384, 708), (1400, 765), (1402, 815)), ((1264, 648), (1240, 672), (1222, 702))):
    ball.rib("iron", line, 0.027)
    ball.rib("silver", line, 0.017, -0.012)
for a in np.linspace(np.pi * 1.15, np.pi * 1.85, 4):  # the hidden back
    ball.rib("iron", [(a, 0.08), (a, 0.3), (a, 0.52)], 0.024, bare=True)
    ball.rib("silver", [(a, 0.10), (a, 0.3), (a, 0.50)], 0.015, -0.012, True)
ball.panel("hatch_rim", "steel", [(1128, 742), (1152, 698), (1192, 686), (1250, 722), (1286, 766), (1276, 812),
                                  (1232, 828), (1172, 796)], 0.016)
ball.panel("hatch", "iron", [(1142, 742), (1162, 708), (1192, 700), (1242, 732), (1270, 768), (1262, 800), (1230, 812),
                             (1182, 786)], 0.022)
for x, y, size in ((1170, 736, 0.040), (1212, 762, 0.044), (1242, 784, 0.036), (1192, 716, 0.024), (1202, 792, 0.022)):
    model.ellipsoid("hatch_works", "steel" if size > 0.03 else "silver", ball.seen(x, y), size, 6, smooth=False)

THIN = 2.06  # height of the thin chimney's gold part
thin = at(1318, 760)
for low, high, half, material in ((0.50, 0.98, 0.060, "gold"), (0.98, 1.66, 0.063, "gold"),
                                  (1.66, 1.70, 0.058, "gold_dark"),
                                  (1.70, 1.96, 0.066, "gold"), (1.96, THIN, 0.060, "gold"),
                                  (THIN, THIN + 0.05, 0.046, "steel_dark"),
                                  (THIN + 0.05, THIN + 0.07, 0.034, "iron"), (THIN + 0.07, THIN + 0.12, 0.044, "steel")):
    centre, turn = thin + [0.008 * (high - 0.5), 0, 0], np.linspace(0, 2 * np.pi, 8, endpoint=False) + np.pi / 8
    ring = half / np.cos(np.pi / 8) * np.stack([np.cos(turn), 0 * turn, np.sin(turn)], 1)
    model.loft("thin_chimney", material, centre + ring + UP * low, centre + ring + UP * high)
model.lathe("thin_foot", "gold", thin, [(0, 0.45), (0.13, 0.50), (0.10, 0.58), (0.072, 0.66), (0.06, 0.74), (0, 0.74)],
            24)

# A brace between the chimneys.
near, far = chimney + [0.10, 1.32, 0.05], thin + [-0.04, 1.69, 0]
model.tube("brace", "steel_dark", np.linspace(near, far, 8), 0.040, 8)
model.tube("brace", "silver", np.linspace(near, far, 8) + [0, 0.032, 0.022], 0.022, 8)
arch = spline([near + [0, -0.20, 0], near + [0.07, -0.13, 0.05], near * 0.5 + far * 0.5 + [0, -0.12, 0],
               far + [-0.06, -0.18, 0],
               far + [0, -0.42, 0]], 6, closed=False)
model.tube("brace", "iron", arch, np.interp(np.linspace(0, 1, len(arch)), (0, 0.5, 1), (0.034, 0.026, 0.026)), 8)
model.tube("brace_plate", "iron", [chimney + [0.10, h, 0.04] for h in (0.98, 1.16, 1.36)], 0.046, 6, smooth=False)
for t in (0.2, 0.82):
    rib = near + (far - near) * t
    model.tube("brace", "steel", [rib, rib + [0, -0.11, 0]], 0.022, 6)

# --- low glazed dome in the middle ------------------------------------------------------------------------
bowl = House(at(640, 1020), (0.508, 0.445), [(0, 1.0), (0.03, 1.0), (0.055, 0.985), (0.075, 0.95), (0.13, 0.86),
                                             (0.19, 0.70), (0.235, 0.50),
                                             (0.262, 0.30), (0.27, 0)])
bowl.body("bowl", "gold_dark")
bowl.belt("gold", 0.035, 0.024)
bowl.belt("gold", 0.075, 0.014)
for outline in (((458, 1122), (530, 1034), (572, 1010), (655, 1022), (735, 1006), (780, 1060), (826, 1115), (755, 1160),
                 (640, 1176), (505, 1168)),
                ((404, 992), (424, 940), (472, 902), (538, 897), (553, 930), (544, 984), (490, 1040), (440, 1102),
                 (408, 1072)),
                ((780, 932), (884, 908), (900, 960), (896, 1040), (862, 1096), (832, 1080), (790, 1020), (766, 985))):
    bowl.panel("glass", "team", outline, 0.014)
bowl.tile("glass", "team", np.pi * 1.24, np.pi * 1.78, 0.085, 0.238, 0.014, 0.95)
bowl.tile("glass", "team", np.pi * 1.08, np.pi * 1.19, 0.085, 0.17, 0.014, 0.7)
turn = np.linspace(0, 2 * np.pi, 28, endpoint=False)
bowl.panel("glass", "team", np.stack([661 + 84 * np.cos(turn), 954 + 45 * np.sin(turn)], 1), 0.02)
hoop = np.array([bowl.seen(661 + 97 * np.cos(a), 954 + 55 * np.sin(a)) for a in turn])
model.tube("bowl_hoop", "gold", hoop, 0.018, 8, closed=True)
for line in (((512, 864), (535, 880), (572, 915)), ((440, 1114), (500, 1052), (572, 992)),
             ((745, 992), (800, 1050), (852, 1112)),
             ((758, 920), (810, 902), (858, 898))):
    bowl.rib("gold", line, 0.016)

# --- dish with petals, on a short foot ----------------------------------------------------------------------
LIP = 0.16  # height of its lip
dish = House(at(1078, 1041, LIP), (0.474, 0.355), [(0, 1.0), (0.03, 0.96), (0.06, 0.88), (0.13, 0.76), (0.23, 0.60),
                                                   (0.33, 0.43),
                                                  (0.40, 0.34), (0.41, 0)])
dish.body("dish", "steel_dark")
under = House(at(1078, 1082), (0.474, 0.355), [(0, 0.62), (0.04, 0.64), (0.10, 0.84), (LIP - 0.01, 0.99),
                                               (LIP + 0.01, 0.99), (LIP + 0.012, 0)])
under.body("dish_foot", "steel")
dish.belt("silver", 0.005, 0.030)
dish.belt("steel", 0.045, 0.020)
PETALS = (((900, 1075), (906, 1012), (950, 966), (988, 952), (1002, 985), (975, 1030), (916, 1090)),
          ((950, 1128), (962, 1070), (1005, 1018), (1038, 1012), (1038, 1062), (1010, 1132), (966, 1140)),
          ((1046, 1148), (1047, 1070), (1070, 1034), (1108, 1036), (1119, 1090), (1114, 1156), (1070, 1162)),
          ((1136, 1062), (1165, 1014), (1203, 1050), (1232, 1118), (1200, 1146), (1166, 1160), (1147, 1120)),
          ((1210, 1012), (1248, 1012), (1284, 1062), (1280, 1088), (1256, 1102), (1226, 1060)),
          ((1210, 932), (1240, 938), (1296, 988), (1300, 1008), (1268, 990), (1226, 965)))
for outline in PETALS:
    middle = np.mean(outline, 0)
    dish.panel("petal_frame", "silver", middle + (np.array(outline) - middle) * 1.08, 0.008)
    dish.panel("petal", "team", outline, 0.018)
for a in np.linspace(np.pi * 1.1, np.pi * 1.9, 6):  # the hidden back
    dish.tile("petal_frame", "silver", a - 0.20, a + 0.20, 0.06, 0.32, 0.008, 0.8)
    dish.tile("petal", "team", a - 0.16, a + 0.16, 0.075, 0.305, 0.018, 0.8)
knob = at(1086, 1041, LIP) + UP * 0.40
model.lathe("knob_collar", "steel_dark", knob, [(0, -0.05), (0.19, -0.05), (0.185, 0.0), (0.165, 0.03), (0.15, 0.03),
                                                (0, 0.03)], 32)
model.lathe("knob", "team", knob, [(0.152 * np.cos(t), 0.02 + 0.085 * np.sin(t)) for t in np.linspace(0, np.pi / 2, 9)],
            32)
model.tube("knob_ring", "silver", [knob + [0.158 * np.cos(a), 0.028, 0.158 * np.sin(a)] for a in turn], 0.013, 6,
           closed=True)
model.tube("dish_lug", "iron", [at(900, 925, 0.2), at(960, 912, 0.22), at(1000, 905, 0.22)], 0.032, 8)

# --- grey still at the front ----------------------------------------------------------------------------------
still = House(at(1086, 1388), (0.335, 0.262), [(0, 0.93), (0.03, 1), (0.08, 1.01), (0.13, 0.96), (0.18, 0.82),
                                               (0.24, 0.62), (0.31, 0.44),
                                               (0.38, 0.33), (0.44, 0.27), (0.45, 0)])
still.body("still", "steel")
still.belt("steel_dark", 0.02, 0.022)
still.belt("silver", 0.10, 0.008)
for x, y in ((925, 1370), (1246, 1380)):
    still.rib("steel_dark", [(x, y - 26), (x, y), (x + (4 if x < 1000 else -4), y + 36)], 0.024)
for k, a in enumerate(np.linspace(np.pi * 1.2, np.pi * 1.8, 3)):
    still.tile("still_plate", "steel_dark" if k % 2 else "silver", a - 0.2, a + 0.2, 0.08, 0.24)
neck = Pipe([(1088, 1320, 34, 0.32), (1091, 1262, 42, 0.36), (1098, 1205, 46, 0.30), (1098, 1160, 46, 0.26)])
neck.draw("steel")
neck.strip("gold", 0.22, 0.56, 1.3, 3.0)
neck.collar("steel_dark", 0.62, 1.1, 0.02)
model.ellipsoid("neck_bolt", "iron", at(1138, 1235, 0.30), (0.04, 0.05, 0.05), 6, smooth=False)

# --- pipes round the floor ----------------------------------------------------------------------------------------
gold = Pipe([(225, 690, 40, 0.24), (180, 748, 46, 0.18), (138, 820, 46, 0.13), (124, 900, 50, 0.12),
             (122, 990, 46, 0.11), (135, 1080, 46, 0.11),
             (170, 1170, 46, 0.10), (225, 1265, 46, 0.10), (285, 1350, 48, 0.10), (343, 1413, 42, 0.09)])
gold.draw("gold")
model.ellipsoid("gold_end", "gold", gold.path[-1], (0.074, 0.074, 0.074), 10)
gold.strip("gold_dark", 0.02, 0.30, 0.2, 0.7, 0.0, 0.06)
gold.strip("silver", 0.70, 0.82, 1.9, 2.9)
gold.strip("gold", 0.44, 0.54, 1.2, 1.9, 0.0, 0.10)
gold.rail("gold_dark", 0.46, 0.98, 2.95, 2.95, 0.014)

saddle = at(150, 890, 0.12)  # the big gold clamp
for half, low, high, deep, material in ((0.176, -0.12, 0.12, 0.085, "gold"), (0.150, 0.12, 0.155, 0.068, "gold"),
                                        (0.092, 0.155, 0.18, 0.040, "gold")):
    outline = [(-1, -0.75), (-0.88, -1), (0.88, -1), (1, -0.75), (1, 0.75), (0.88, 1), (-0.88, 1), (-1, 0.75)]
    model.loft("saddle", material, *[[saddle + [x * half * s, h, z * deep * s] for x, z in outline]
                                     for h, s in ((low, 1.0), (high, 0.94))])
model.loft("saddle", "gold_dark", *[[saddle + [x * 0.186, h, 0.02 + z * 0.10] for x,
                                     z in ((-1, -1), (-1, 1), (1, 1), (1, -1))]
                                    for h in (-0.12, 0.0)])

grey = Pipe([(285, 735, 38, 0.20), (240, 772, 46, 0.16), (212, 830, 40, 0.13), (190, 920, 34, 0.11),
             (192, 1000, 34, 0.10), (212, 1090, 34, 0.10),
             (250, 1190, 40, 0.10), (320, 1285, 44, 0.10), (395, 1368, 46, 0.10), (480, 1420, 44, 0.09),
             (580, 1458, 42, 0.09),
             (680, 1484, 34, 0.08), (780, 1490, 32, 0.08), (870, 1482, 34, 0.09), (935, 1456, 42, 0.12),
             (990, 1408, 42, 0.17),
             (1030, 1392, 38, 0.18), (1075, 1400, 34, 0.17)])
grey.draw("steel_dark")
grey.strip("silver", 0.05, 0.13, 0.6, 2.6)
grey.rail("steel", 0.20, 0.33, 1.4, 1.4, 0.022)
grey.rail("iron", 0.18, 0.52, 2.5, 2.5, 0.024)
grey.strip("silver", 0.385, 0.495, 1.15, 1.75)
grey.strip("silver", 0.40, 0.495, 0.45, 0.95)
grey.rail("black", 0.37, 0.50, 1.05, 1.05, 0.010)
grey.strip("steel", 0.72, 0.80, 0.9, 2.0)
grey.strip("steel", 0.85, 0.91, 0.9, 2.0)
for where, material, swell, thick in ((0.36, "silver", 1.22, 0.022), (0.175, "iron", 1.1, 0.016),
                                      (0.50, "iron", 1.1, 0.020),
                                      (0.66, "iron", 1.12, 0.016), (0.712, "gold", 1.16, 0.016),
                                      (0.80, "gold", 1.18, 0.026),
                                      (0.815, "gold", 1.22, 0.030), (0.83, "gold", 1.18, 0.026)):
    grey.collar(material, where, swell, thick)
rng = np.random.default_rng(6)
for k, where in enumerate(np.linspace(0.515, 0.655, 20)):  # rubbly casing where the pipe turns the corner
    middle = grey.point(where, rng.uniform(0.3, 2.8), 0.62)
    size = rng.uniform(0.055, 0.075)
    model.boulder("casing", ("steel", "silver", "steel")[k % 3], middle - UP * size * 0.6, (size, size * 0.9, size),
                  20 + k)
hood = [still.seen(x, y) for x, y in ((975, 1420), (985, 1378), (1015, 1362), (1042, 1378), (1046, 1420), (1025, 1450))]
model.tube("still_hood", "iron", spline(hood, 5, closed=False), 0.022, 8)

lamp = at(126, 1186, 0.09)  # silver fitting on the outside of the gold pipe
model.ellipsoid("fitting", "silver", lamp + [0.005, 0.03, -0.03], (0.062, 0.07, 0.066), 7, smooth=False)
model.ellipsoid("fitting", "steel", lamp + [-0.004, 0.0, 0.055], (0.056, 0.085, 0.055), 6, smooth=False)
model.ellipsoid("fitting", "silver", lamp + [0.005, 0.06, 0.07], (0.024, 0.024, 0.024), 6)

north = Pipe([(585, 495, 38, 0.48), (650, 488, 37, 0.47), (730, 485, 36, 0.43), (810, 484, 36, 0.37),
              (870, 488, 38, 0.32), (930, 495, 38, 0.28)])
north.draw("steel_dark")
north.strip("steel", 0.18, 0.60, 0.7, 1.5)
north.strip("silver", 0.62, 0.78, 1.3, 2.5, 0.0, 0.2)
north.rail("iron", 0.15, 0.85, 0.3, 0.3, 0.012)
for where, material in ((0.14, "iron"), (0.62, "iron"), (0.80, "steel"), (0.88, "iron")):
    north.collar(material, where, 1.12, 0.018)

east = Pipe([(1335, 815, 30, 0.12), (1345, 850, 34, 0.12), (1364, 905, 38, 0.12), (1372, 985, 38, 0.11),
             (1366, 1055, 38, 0.10),
             (1360, 1120, 32, 0.10), (1343, 1184, 32, 0.10), (1294, 1252, 36, 0.10), (1234, 1316, 40, 0.11),
             (1180, 1350, 36, 0.12)])
east.draw("steel_dark")
east.strip("silver", 0.14, 0.30, 0.8, 2.6)
east.strip("gold", 0.33, 0.44, 1.0, 2.4)
east.strip("steel", 0.66, 0.90, 1.2, 1.9)
east.strip("steel", 0.48, 0.54, 0.4, 2.7, 0.0, 0.2)
for where, material in ((0.10, "iron"), (0.31, "steel"), (0.455, "steel_dark"), (0.56, "silver"), (0.65, "steel"),
                        (0.92, "iron")):
    east.collar(material, where, 1.12, 0.018)
model.loft("east_clamp", "steel", *[[at(1368, 1048, 0.10) + [x * 0.086, h, z * 0.06] for x,
                                     z in ((-1, -1), (-1, 1), (1, 1), (1, -1))]
                                    for h in (-0.10, 0.07)])
model.tube("east_clamp", "silver", [at(1338, 1046, 0.18), at(1384, 1046, 0.18)], 0.022, 8)

for pieces in model.parts.values():  # nothing sinks below the ground
    for triangles, _ in pieces:
        triangles[..., 1] = np.maximum(triangles[..., 1], 0)
model.save(HERE / "inn2b0.glb")
