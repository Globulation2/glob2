#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Inn level 2 (inn1b0), modelled by hand from its HD sprite.

Three houses joined by fat pipes round an open floor: a horned hut at the back left, a
bell-shaped tent with a tall spire at the back right, and a low glazed dome at the front
right. A small chimney stands on the back pipe and a knotted pod on the front left bend.

`at(x, y, height)` takes a pixel of the 256 px HD sprite enlarged to 1024 px, and a
height in map tiles, so a part moves by pointing at a new place in the art. The back
is invented: the sprite does not show it. README.md beside this file has the steps.

    python content-src/gfx/authored/buildings/inn1b0.py    # rewrites inn1b0.glb
"""
import sys
from pathlib import Path

import numpy as np
from scipy.spatial import Delaunay

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[3] / "tools/artwork"))
from building_mesh import Model, SpriteView, ring_faces, spline, unit  # noqa: E402

PIXELS = 512  # enlarged sprite pixels in a tile
at = SpriteView(1024, tiles=2)
model = Model("inn_level_2", {
    "shell": ((250, 236, 230), 0.45),
    "tan": ((188, 162, 140), 0.7),
    "copper": ((172, 114, 96), 0.6),
    "copper_mid": ((130, 82, 69), 0.7),
    "copper_dark": ((78, 44, 38), 0.8),
    "door": ((74, 46, 38), 0.95),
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
        height = np.linspace(self.top + 0.01, 0, 1500)
        ray = np.array([at(x, y, h) for h in (height[0], height[-1])])
        ray = ray[0] + (ray[1] - ray[0]) * np.linspace(0, 1, len(height))[:, None]
        gap = self.outside(ray)
        inside = np.flatnonzero(gap < 0)
        return ray[inside[0] if len(inside) else gap.argmin()]

    def around(self, angle, height):
        """The surface point at a bearing (0 right, pi / 2 toward the viewer) and height."""
        reach = np.interp(height, *self.curve.T)
        return self.ground + self.radii * [np.cos(angle) * reach, height, np.sin(angle) * reach]

    def body(self, name, material, sides=56):
        angle = np.linspace(0, 2 * np.pi, sides, endpoint=False)
        rings = [[self.around(a, h) for a in angle] for h in self.curve[:, 0]]
        rings = [np.tile(self.ground, (sides, 1)), *rings]
        model.solid(name, material, np.concatenate(rings), ring_faces(len(rings), sides))

    def shows(self, x, y):
        """Whether a sprite pixel falls well inside the house's outline."""
        return self.outside(self.seen(x, y)) < 0 and all(self.outside(self.seen(x + d, y)) < 0 for d in (-14, 14))

    def rib(self, material, points, radius=0.016, sink=0.0, bare=False):
        """A bar over the surface, through sprite pixels or, if `bare`, (bearing, height) points."""
        points = spline(points, 3, closed=False)
        path = np.array([self.around(*p) if bare else self.seen(*p) for p in points])
        path[1:-1] = (path[:-2] + 2 * path[1:-1] + path[2:]) / 4
        normal = self.normal(path)
        model.tube("rib", material, path - normal * sink, radius, 6)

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

    def __init__(self, points, steps=10):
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
        columns, rows = 16, 7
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


def tangle(house, x, y, spread, count, seed, materials=("tan", "copper", "copper_dark")):
    """Knotted roots on a house's surface about a sprite pixel."""
    rng = np.random.default_rng(seed)
    for k in range(count):
        start = np.array([x, y]) + rng.uniform(-1, 1, 2) * spread
        heading, line = rng.uniform(0, 2 * np.pi), [start]
        for _ in range(4):
            heading += rng.uniform(-1.1, 1.1)
            line.append(line[-1] + np.array([np.cos(heading), np.sin(heading)]) * 22)
        line = [point for point in line if house.shows(*point)]
        if len(line) < 3:
            continue
        house.rib(materials[k % len(materials)], line, rng.uniform(0.009, 0.017))


# --- horned hut, back left --------------------------------------------------------------------------
hut = House(at(205, 458), (0.36, 0.262), [(0, 0.97), (0.06, 1), (0.2, 1), (0.34, 0.97), (0.46, 0.85), (0.54, 0.66),
                                          (0.58, 0.4), (0.595, 0)])
hut.body("hut", "copper_mid")
hut.panel("doorway", "door", [(118, 440), (150, 385), (200, 352), (208, 440), (206, 538), (138, 538)], 0.004)
hut.panel("doorway", "door", [(248, 400), (275, 345), (318, 372), (346, 430), (340, 490), (300, 512), (248, 508)], 0.004)
hut.panel("brow", "shell", [(168, 325), (212, 290), (262, 262), (305, 262), (318, 290), (296, 322), (240, 332),
                            (190, 349)], 0.05)
hut.panel("cheek", "shell", [(98, 275), (112, 257), (124, 275), (112, 306)], 0.03)
hut.panel("cheek", "shell", [(150, 256), (202, 256), (175, 284)], 0.02)
hut.panel("cheek", "shell", [(210, 362), (232, 356), (236, 378), (222, 386)], 0.04)
hut.panel("cheek", "shell", [(310, 340), (328, 330), (352, 372), (340, 384)], 0.03)
for material, radius, line in (
        ("copper", 0.022, ((112, 470), (122, 410), (160, 362), (240, 338), (310, 338), (350, 400), (362, 460),
                           (345, 510))),
        ("tan", 0.026, ((222, 345), (230, 420), (222, 480), (228, 555))),
        ("copper", 0.014, ((243, 380), (244, 440), (240, 512))),
        ("tan", 0.018, ((330, 350), (368, 420), (388, 482), (345, 512))),
        ("copper", 0.018, ((228, 520), (290, 525), (345, 512))),
        ("tan", 0.022, ((125, 553), (190, 560), (265, 556))), ("copper", 0.026,
                                                               ((165, 312), (205, 272), (262, 240), (290, 238))),
        ("copper_dark", 0.024, ((100, 252), (170, 250), (240, 246))), ("copper", 0.016,
                                                                       ((60, 320), (52, 400), (70, 500), (95, 545))),
        ("copper", 0.018, ((318, 285), (345, 330), (372, 380)))):
    hut.rib(material, line, radius)
tangle(hut, 75, 385, (32, 90), 40, 3, ("tan", "copper", "copper_dark", "tan", "copper"))
for x, y, tip, material, lean in ((137, 268, 0.29, "copper", 0.0), (266, 268, 0.35, "copper_mid", -0.01)):  # horns
    foot = hut.seen(x, y) - UP * 0.03
    path = spline([foot, foot + UP * tip * 0.5 + [lean, 0, -0.01], foot + UP * tip + [lean * 2, 0, 0.0]], 6, closed=False)
    model.tube("horn", material, path, np.linspace(0.088, 0.004, len(path)) ** 1.0, 14)
model.ellipsoid("horn_face", "shell", hut.seen(137, 268) + [0.004, 0.09, 0.045], (0.034, 0.05, 0.03), 8)
for k, a in enumerate(np.linspace(np.pi * 1.08, np.pi * 1.92, 6)):  # the hidden back
    hut.rib("copper", [(a, 0.02), (a, 0.3), (a + 0.05, 0.52)], 0.02, bare=True)
    if k < 5:
        hut.tile("back_panel", "shell" if k % 2 else "copper_dark", a + 0.1, a + 0.43, 0.12, 0.42, 0.012, 0.9)
for angle, material, radii in ((2.95, "copper_dark", (0.05, 0.06, 0.06)), (2.45, "copper", (0.05, 0.05, 0.06)),
                               (0.62, "copper", (0.07, 0.05, 0.05)), (0.25, "copper_dark", (0.05, 0.12, 0.06)),
                               (1.75, "tan", (0.12, 0.035, 0.04)), (1.2, "tan", (0.07, 0.035, 0.04))):  # feet
    model.ellipsoid("hut_foot", material, hut.around(angle, 0.03), radii, 5, smooth=False)

# --- bell tent, back right ------------------------------------------------------------------------------
tent = House(at(790, 442), (0.41, 0.355), [(0, 1.0), (0.05, 1.03), (0.17, 1.01), (0.26, 0.93), (0.36, 0.74), (0.48, 0.52),
                                           (0.60, 0.38), (0.72, 0.30), (0.84, 0.26), (0.90, 0.22), (0.92, 0)])
tent.body("tent", "copper_mid", 60)
for outline in (((640, 322), (700, 312), (722, 290), (728, 238), (738, 250), (734, 318), (705, 350), (660, 380),
                 (632, 400)),
                ((757, 252), (778, 252), (797, 290), (797, 408), (775, 412), (724, 448), (719, 392), (752, 330)),
                ((810, 256), (825, 252), (843, 325), (895, 372), (942, 414), (898, 404), (893, 432), (862, 410),
                 (838, 430), (836, 350)),
                ((620, 468), (655, 440), (688, 436), (696, 456), (672, 474), (626, 497)),
                ((740, 466), (770, 447), (796, 484), (790, 538)), ((851, 454), (870, 450), (891, 456), (890, 490),
                                                                   (854, 493)),
                ((915, 440), (932, 432), (970, 470), (956, 524), (944, 482), (920, 470)),
                ((884, 304), (900, 302), (924, 344), (906, 334))):
    tent.panel("tent_panel", "shell", outline, 0.014)
tent.panel("tent_door", "door", [(612, 530), (655, 492), (705, 478), (740, 505), (788, 586), (700, 588), (640, 572)],
           0.004)
for material, radius, line in (
        ("copper", 0.021, ((742, 232), (742, 310), (700, 372), (630, 420), (572, 482))),
        ("copper", 0.021, ((800, 235), (806, 330), (812, 430), (818, 520), (818, 596))),
        ("copper", 0.019, ((835, 232), (862, 300), (920, 365), (990, 420))),
        ("copper_dark", 0.017, ((850, 232), (900, 290), (960, 345), (996, 400))),
        ("copper", 0.017, ((722, 232), (700, 285), (610, 312))),
        ("tan", 0.020, ((575, 532), (640, 478), (700, 442), (748, 505), (796, 590))),
        ("copper", 0.018, ((610, 480), (655, 428), (712, 418), (745, 448), (775, 425), (812, 440))),
        ("copper", 0.018, ((818, 460), (840, 435), (866, 420), (900, 450), (906, 520), (880, 580))),
        ("copper", 0.018, ((902, 440), (915, 420), (960, 440), (985, 480), (965, 540))),
        ("tan", 0.018, ((632, 566), (700, 570), (775, 588)))):
    tent.rib(material, line, radius)
for k, a in enumerate(np.linspace(np.pi * 1.0, np.pi * 2.0, 8)):  # the hidden back
    tent.rib("copper", [(a, 0.02), (a, 0.22), (a, 0.45), (a, 0.86)], 0.019, bare=True)
    if k < 7:
        tent.tile("tent_panel", "shell", a + 0.08, a + 0.37, 0.30, 0.74, 0.014, 0.8)
        tent.tile("tent_panel", "copper_dark" if k % 2 else "shell", a + 0.10, a + 0.35, 0.06, 0.22, 0.014)
for x, y, h in ((585, 400, 0.30), (588, 500, 0.08), (992, 490, 0.12), (980, 420, 0.2)):  # clamps on the tent's sides
    side = -1 if x < 790 else 1
    model.ellipsoid("tent_clamp", "copper_dark", at(x, y, h), (0.036, 0.095, 0.06), 6, smooth=False)
    model.ellipsoid("tent_clamp_plate", "copper", at(x, y, h) + [side * 0.018, 0.02, 0.03], (0.026, 0.06, 0.04), 6,
                    smooth=False)

# --- spire on the tent -------------------------------------------------------------------------------------
spire = tent.ground
SPIRE = 1.55  # height of its top
model.lathe("spire_foot", "copper_dark", spire, [(0, 0.80), (0.135, 0.80), (0.14, 0.86), (0.13, 0.90), (0.132, 1.0),
                                                 (0.115, 1.03),
                                                 (0, 1.03)], 8)
model.lathe("spire", "copper", spire, [(0, 0.95), (0.092, 0.95), (0.085, 1.05), (0.08, 1.38), (0, 1.38)], 12)
model.lathe("spire_collar", "tan", spire, [(0.08, 0.90), (0.145, 0.90), (0.148, 0.925), (0.08, 0.935)], 24)
model.lathe("spire_head", "copper_mid", spire, [(0.070, 1.34), (0.084, 1.37), (0.088, 1.43), (0.078, 1.50), (0.055, 1.55),
                                                (0.045, SPIRE), (0.03, SPIRE), (0.03, 1.5), (0, 1.5)], 10)
for k in range(8):  # pale slats up the column
    a = np.pi / 2 + k * np.pi / 4
    out = np.array([np.cos(a), 0, np.sin(a)])
    material = "shell" if k in (0, 3, 5) else "copper_dark" if k % 2 else "tan"
    model.tube("spire_slat", material, [spire + out * r + UP * h for r, h in ((0.092, 0.94), (0.076, 1.1),
                                                                              (0.072, 1.36))], 0.024, 7)
for k in range(5):  # claws over the head
    a = 2 * np.pi * k / 5 + 0.6
    out = np.array([np.cos(a), 0, np.sin(a)])
    claw = spline([spire + out * r + UP * h for r, h in ((0.085, 1.34), (0.096, 1.43), (0.075, 1.52), (0.03, 1.585))],
                  5, closed=False)
    model.tube("spire_claw", "copper", claw, np.linspace(0.018, 0.006, len(claw)), 6)

# A lantern on a bracket, left of the spire.
bracket = [at(x, y) * [1, 0, 1] + UP * h for x, y, h in ((748, 442, 1.37), (720, 442, 1.35), (694, 442, 1.35))]
model.tube("bracket", "copper", spline(bracket, 5, closed=False), 0.014, 8)
lantern = bracket[-1]
model.tube("bracket", "copper", spline([lantern, lantern + [0, -0.12, 0], lantern + [0.005, -0.27, 0],
                                        lantern + [0.045, -0.36, 0],
                                        lantern + [0.11, -0.39, 0]], 5, closed=False), 0.018, 8)
model.tube("lantern_stem", "shell", [lantern + [-0.006, -0.03, 0.012], lantern + [-0.006, -0.16, 0.014]], 0.017, 8)
model.lathe("lantern", "copper_dark", lantern, [(0, -0.02), (0.022, 0), (0.05, 0.08), (0.046, 0.12), (0.012, 0.21),
                                                (0, 0.23)], 6)
model.ellipsoid("lantern_light", "shell", lantern + [0, 0.10, 0.032], (0.026, 0.035, 0.02), 8)


def windsock(mouth, length, bulb, bar):
    """A team-coloured pennant that streams out to the right from a round mouth."""
    line = [mouth + [x * length, y, 0] for x, y in ((-0.02, 0), (0.12, 0.004), (0.25, 0), (0.40, -0.004), (0.9, -0.002),
                                                    (0.97, 0), (1, 0))]
    model.tube("windsock", "team", line, [bulb * 0.55, bulb, bulb * 0.95, bar, bar * 0.95, bar * 0.7, 0.004], 16)


windsock(at(825, 38) * [1, 0, 0] + spire * [0, 0, 1] + UP * 1.52, 0.27, 0.056, 0.029)
model.tube("windsock_arm", "copper", [spire + UP * 1.50, spire + UP * 1.52 + [0.09, 0, 0]], 0.028, 8)

# --- glazed dome, front right ---------------------------------------------------------------------------------
dome = House(at(762, 927), (0.43, 0.35), [(0, 0.95), (0.05, 1.0), (0.14, 1.0), (0.24, 0.93), (0.34, 0.79), (0.41, 0.59),
                                          (0.46, 0.33),
                                           (0.48, 0)])
dome.body("dome", "copper_mid", 60)
GLASS = (((597, 888), (625, 860), (690, 850), (718, 868), (712, 930), (690, 966), (655, 950)),
         ((738, 962), (752, 925), (778, 868), (805, 852), (842, 888), (882, 945), (868, 982), (800, 996), (752, 988)),
         ((850, 832), (880, 824), (925, 856), (952, 890), (938, 910), (900, 898)),
         ((816, 768), (838, 752), (868, 762), (884, 782), (850, 796), (822, 792)),
         ((590, 812), (612, 775), (640, 758), (698, 776), (702, 798), (650, 806)),
         ((672, 748), (715, 733), (750, 740), (742, 755), (704, 756)))
for outline in GLASS:
    middle = np.mean(outline, 0)
    dome.panel("glass_frame", "shell", middle + (np.array(outline) - middle) * 1.10, 0.010)
    dome.panel("glass", "team", outline, 0.020)
for material, radius, line in (
        ("copper", 0.024, ((762, 800), (742, 860), (726, 930), (728, 1002))),
        ("copper", 0.024, ((762, 800), (815, 845), (880, 915), (945, 965))),
        ("copper", 0.022, ((762, 800), (840, 806), (920, 825), (985, 880))),
        ("copper", 0.022, ((762, 800), (700, 822), (620, 838), (548, 880))),
        ("copper_dark", 0.020, ((762, 800), (735, 768), (660, 768), (600, 760))),
        ("copper_dark", 0.020, ((762, 800), (790, 765), (815, 742), (880, 742)))):
    dome.rib(material, line, radius)
model.ellipsoid("dome_boss", "tan", dome.ground + UP * 0.475, (0.05, 0.03, 0.045), 8, smooth=False)
for a in np.linspace(np.pi * 1.12, np.pi * 1.88, 5):  # the hidden back
    dome.tile("glass_frame", "shell", a - 0.21, a + 0.21, 0.13, 0.36, 0.010, 0.75)
    dome.tile("glass", "team", a - 0.17, a + 0.17, 0.15, 0.34, 0.020, 0.75)
    dome.rib("copper", [(a - 0.27, 0.05), (a - 0.27, 0.25), (a - 0.25, 0.4), (a - 0.1, 0.48)], 0.02, bare=True)

# Its jagged skirt: copper claws all round, with bigger ones at the front.
for k in range(26):
    a = 2 * np.pi * k / 26 + 0.05
    out = unit(np.array([np.cos(a) * 0.43, 0, np.sin(a) * 0.345]))
    big = 1.0 + 0.25 * np.sin(k * 2.4)
    foot = dome.around(a, 0.10)
    claw = [foot + UP * 0.09 - out * 0.03, foot + out * 0.012 * big + UP * 0.03, foot + out * 0.022 * big - UP * 0.10]
    material = ("copper", "copper_dark", "copper", "tan", "copper_mid")[k % 5]
    model.tube("skirt", material, spline(claw, 4, closed=False), np.interp(np.linspace(0, 1, 9), (0, 0.5, 1),
                                                                           (0.022, 0.040, 0.010)) * big, 6, smooth=False)
for line, material, radius in ((((585, 990), (615, 1040), (640, 1066)), "shell", 0.026),
                               (((610, 975), (655, 1030), (672, 1045)), "shell", 0.018),
                               (((560, 960), (600, 960), (640, 1000), (665, 1040)), "tan", 0.022),
                               (((556, 965), (565, 1015), (600, 1062)), "copper", 0.024),
                               (((710, 1070), (725, 1035), (750, 1015), (800, 1040), (835, 1062)), "copper", 0.022),
                               (((782, 1022), (805, 1040), (825, 1058)), "shell", 0.013)):
    path = spline([at(x, y, 0.06 + max(1060 - y, 0) / 700) for x, y in line], 6, closed=False)
    model.tube("front_claw", material, path, radius, 8)
tangle(dome, 905, 1010, (35, 30), 14, 8)
tangle(dome, 665, 825, (55, 14), 8, 5)
model.boulder("skirt_knot", "copper_mid", at(905, 1066), (0.085, 0.09, 0.07), 3)
model.boulder("skirt_knot", "copper_mid", at(958, 1000), (0.075, 0.10, 0.07), 5)
model.boulder("skirt_knot", "tan", at(935, 1030), (0.05, 0.14, 0.05), 9)

# Posts round the dome: two behind it, a clawed pair beside it.
for x, y, top, half, material in ((630, 800, 0.545, 0.012, "copper"), (779, 790, 0.56, 0.046, "copper_mid")):
    post = at(x, y)
    model.lathe("post", material, post, [(0, 0), (half * 1.3, 0), (half, 0.3), (half, top - 0.03), (half * 0.5, top),
                                         (0, top)], 8)
post = at(786, 790) + UP * 0.45
model.loft("post_plate", "shell", *[[post + [x, y, z] for x, y in ((-0.018, -0.06), (0.024, -0.06), (0.024, 0.06),
                                                                   (-0.018, 0.06))]
                                    for z in (0.03, 0.062)])
beside = at(546, 916)
side_post = spline([beside + p for p in ([0, 0, 0], [0, 0.2, 0], [-0.004, 0.45, 0], [0, 0.6, 0], [0.028, 0.665, 0])], 5,
                   closed=False)
model.tube("side_post", "copper_dark", side_post, np.linspace(0.055, 0.012, 21), 8, smooth=False)
model.ellipsoid("side_post_plate", "shell", beside + [-0.004, 0.42, 0.035], (0.024, 0.09, 0.02), 8)
model.ellipsoid("side_post_knuckle", "copper", beside + [0.01, 0.2, 0.01], (0.055, 0.07, 0.055), 5, smooth=False)
for line, material in ((((965, 900, 0.10), (1000, 890, 0.16), (1010, 850, 0.22), (985, 815, 0.24)), "copper"),
                       (((970, 930, 0.08), (1010, 915, 0.12), (1016, 895, 0.18)), "copper"),
                       (((940, 830, 0.2), (985, 822, 0.24), (1012, 838, 0.24)), "copper_dark")):
    path = spline([at(*p) for p in line], 6, closed=False)
    model.tube("side_claw", material, path, np.linspace(0.042, 0.014, len(path)), 8, smooth=False)

# --- pipes round the floor -----------------------------------------------------------------------------------------
west = Pipe([(105, 505, 34, 0.20), (94, 560, 42, 0.15), (92, 640, 45, 0.11), (108, 730, 52, 0.11), (144, 815, 56, 0.11),
             (200, 905, 62, 0.12)])
west.draw("copper")
west.strip("shell", 0.02, 0.62, 1.55, 2.75, -0.3)
west.strip("shell", 0.33, 0.62, 0.25, 1.15, 0.2)
west.strip("shell", 0.55, 0.86, 1.65, 2.6, 0.2)
west.strip("shell", 0.86, 0.99, 0.5, 2.5)
west.rail("tan", 0.18, 0.88, 1.15, 1.75, 0.016, 0.2)
west.rail("copper_dark", 0.02, 0.98, 2.95, 2.95, 0.014)
west.rail("copper_dark", 0.05, 0.98, 0.1, 0.1, 0.014)
for where in (0.30, 0.60, 0.86):
    west.collar("tan" if where < 0.5 else "copper", where, 1.05)
for x, y, material in ((46, 632, "tan"), (72, 752, "tan"), (150, 740, "copper_dark"),
                       (133, 668, "copper_dark")):  # wall brackets
    low = at(x, y, 0.12)
    model.loft("pipe_clamp", material, *[[low + [i * 0.026, h, j * 0.062] for i,
                                          j in ((-1, -1), (-1, 1), (1, 1), (1, -1))]
                                         for h in (-0.12, 0.06)])

south = Pipe([(275, 940, 50, 0.10), (340, 973, 47, 0.09), (420, 994, 42, 0.08), (500, 1003, 36, 0.07),
              (590, 1012, 36, 0.07)])
south.draw("copper_mid")
south.strip("shell", 0.20, 0.62, 0.7, 2.3)
south.strip("shell", 0.66, 0.95, 0.8, 2.9)
south.collar("copper", 0.17, 1.12, 0.022)
south.collar("copper_dark", 0.64, 1.10, 0.014)
south.collar("tan", 0.94, 1.15, 0.018)

north = Pipe([(335, 350, 40, 0.13), (390, 348, 36, 0.12), (440, 335, 32, 0.12), (490, 328, 32, 0.12),
              (545, 322, 30, 0.14),
              (590, 350, 34, 0.18), (610, 400, 34, 0.18)])
north.draw("copper_mid")
north.strip("shell", 0.06, 0.24, 0.7, 2.2)
north.strip("shell", 0.30, 0.52, 0.5, 1.6)
north.strip("shell", 0.58, 0.66, 0.9, 2.0)
north.strip("shell", 0.72, 0.80, 0.9, 1.9)
for where, material in ((0.05, "copper_dark"), (0.26, "tan"), (0.56, "copper"), (0.69, "tan"), (0.83, "copper")):
    north.collar(material, where, 1.1, 0.016)

east = Pipe([(905, 545, 40, 0.16), (915, 600, 44, 0.14), (918, 665, 48, 0.13), (915, 730, 48, 0.13),
             (900, 800, 46, 0.13)])
east.draw("copper_mid")
east.strip("shell", 0.16, 0.44, 0.7, 2.5, 0.5)
east.strip("shell", 0.62, 0.78, 1.4, 2.8, -0.4)
east.rail("tan", 0.10, 0.75, 0.6, 2.4, 0.018, 0.5)
east.rail("tan", 0.40, 0.90, 2.8, 0.6, 0.018, -0.3)
east.rail("copper_dark", 0.05, 0.9, 0.2, 0.4, 0.018)
east.collar("copper", 0.12, 1.1, 0.02)
east.collar("copper", 0.80, 1.1, 0.02)
model.loft("pipe_clamp", "tan", *[[at(960, 690, 0.12) + [i * 0.028, h, j * 0.05] for i,
                                   j in ((-1, -1), (-1, 1), (1, 1), (1, -1))]
                                  for h in (-0.12, 0.05)])

# --- knotted pod on the front left bend -----------------------------------------------------------
pod = House(at(256, 944), (0.20, 0.15), [(0, 0.85), (0.05, 1), (0.13, 0.98), (0.20, 0.82), (0.25, 0.5), (0.27, 0)])
pod.body("pod", "copper_mid", 40)
pod.panel("pod_shell", "shell", [(228, 868), (262, 840), (302, 848), (305, 890), (272, 912), (252, 890)], 0.024)
pod.panel("pod_shell", "shell", [(176, 880), (192, 868), (206, 890), (190, 908)], 0.024)
pod.panel("pod_shell", "shell", [(184, 968), (202, 952), (240, 972), (226, 982)], 0.018)
for material, line in (("tan", ((150, 880), (190, 850), (240, 838), (300, 832), (340, 880))),
                       ("tan", ((205, 870), (222, 910), (215, 950), (250, 972), (280, 940), (300, 905))),
                       ("copper", ((330, 900), (318, 950), (295, 990))),
                       ("copper", ((165, 900), (200, 930), (240, 925), (258, 895))),
                       ("tan", ((335, 860), (355, 890), (372, 915))), ("copper_dark",
                                                                       ((205, 935), (235, 950), (262, 945)))):
    pod.rib(material, line, 0.015)
tangle(pod, 255, 930, (50, 30), 9, 11)
for x, y, height, radius, material in ((297, 930, 0.40, 0.045, "tan"), (262, 920, 0.33, 0.03, "copper")):
    model.lathe("pod_spike", material, at(x, y), [(0, 0), (radius, 0), (radius, height * 0.6), (0.004, height),
                                                  (0, height)], 7)

# --- chimney on the back pipe ---------------------------------------------------------------------
STACK = 0.86  # height of its cap
stack = at(484, 362)
model.lathe("stack_foot", "copper", stack, [(0, 0.07), (0.075, 0.07), (0.092, 0.13), (0.08, 0.20), (0.06, 0.27),
                                            (0, 0.27)], 14)
path = spline([stack + [0.02, 0.22, 0], stack + [-0.02, 0.33, 0], stack + [0.0, 0.45, 0], stack + [-0.02, 0.61, 0],
               stack + [-0.045, 0.75, 0], stack + [0.0, STACK, 0]], 8, closed=False)
model.tube("stack", "copper", path, np.interp(np.linspace(0, 1, len(path)), (0, 0.25, 0.45, 0.6, 0.85, 1),
                                              (0.075, 0.052, 0.062, 0.05, 0.056, 0.045)), 12)
model.tube("stack_vein", "copper_dark", path[6:34] + [0.03, 0, 0.045], 0.012, 7)
model.ellipsoid("stack_eye", "copper_dark", stack + [-0.03, 0.64, 0.045], (0.02, 0.032, 0.014), 8)
model.ellipsoid("stack_eye", "shell", stack + [-0.052, 0.64, 0.035], (0.012, 0.035, 0.016), 8)
for width, low, high, material in ((0.034, 0.0, 0.26, "copper_dark"), (0.038, 0.07, 0.19,
                                                                       "tan")):  # a box on its left side
    box = stack + [-0.095, 0.46, 0.0]
    model.loft("stack_box", material, *[[box + [i * width, h, j * (width + 0.016)] for i,
                                         j in ((-1, -1), (-1, 1), (1, 1), (1, -1))]
                                        for h in (low, high)])
model.tube("stack_box_arm", "copper_dark", spline([stack + [-0.10, 0.70, 0], stack + [-0.085, 0.80, 0],
                                                   stack + [-0.02, 0.87, 0]], 5, closed=False), 0.03, 8)
windsock(stack + UP * (STACK + 0.02), 0.29, 0.060, 0.038)
brace = [stack + [-0.20, 0.13, 0], stack + [-0.12, 0.24, 0], stack + [-0.03, 0.36, 0]]  # a pale fin against the pipe
model.tube("stack_brace", "copper", brace, 0.035, 8)
model.tube("stack_brace", "shell", [p + [-0.012, 0.012, 0.022] for p in brace], 0.026, 8)

for pieces in model.parts.values():  # nothing sinks below the ground
    for triangles, _ in pieces:
        triangles[..., 1] = np.maximum(triangles[..., 1], 0)
model.save(HERE / "inn1b0.glb")
