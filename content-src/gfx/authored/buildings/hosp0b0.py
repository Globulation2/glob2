#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Hospital level 1 (hosp0b0), modelled by hand from its HD sprite.

A clay mound grown round a pool: one skin of rings, whose shape is given by bearing
(degrees round the pool's axis: 0 is right, 90 toward the viewer) in the tables below.
`at(x, y, height)` takes a pixel of the HD sprite enlarged to 1024 px, and a height in
map tiles; `wall(x, y, out)` is the point of the mound behind a pixel. The back is
invented: the sprite does not show it.

    python content-src/gfx/authored/buildings/hosp0b0.py    # rewrites hosp0b0.glb
"""
import sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[3] / "tools/artwork"))
from building_mesh import Model, SpriteView, ring_faces, spline  # noqa: E402

at = SpriteView(1024, tiles=2)
model = Model("hospital_level_1", {
    "clay": ((178, 128, 76), 0.85),
    "clay_light": ((208, 160, 100), 0.8),
    "clay_dark": ((92, 58, 30), 0.95),
    "iron": ((92, 92, 98), 0.45),
    "iron_light": ((150, 150, 156), 0.4),
    "team": ((20, 160, 32), 0.25),
})

RIM = 0.90    # height at which the pool's axis was traced
POOL = 0.83   # height of the liquid
SIDES = 240   # points around the mound
axis = at(522, 365, RIM) * [1, 0, 1]
bearings = np.linspace(-180, 180, SIDES, endpoint=False)


def table(*pairs):
    """A smooth function of the bearing through (degrees, value) pairs."""
    degrees, values = np.array(sorted(pairs), float).T
    fine = np.interp(np.arange(-180, 180), degrees, values, period=360)
    kernel = np.exp(-(np.arange(-12, 13) / 4.5)**2)
    fine = np.convolve(np.r_[fine[-12:], fine, fine[:12]], kernel / kernel.sum(), "valid")
    return lambda a: np.interp(a, np.arange(-180, 180), fine, period=360)


def bump(a, middle, width):
    """1 at a bearing, falling to 0 about `width` degrees away."""
    return np.exp(-(((a - middle + 180) % 360 - 180) / width)**2)


def oval(a, across, deep, back):
    """From the axis to an ellipse whose middle lies `back` tiles behind it."""
    c, s = np.cos(np.radians(a)), np.sin(np.radians(a))
    m = (c / across)**2 + (s / deep)**2
    n = s * back / deep**2
    return (-n + np.sqrt(n**2 - m * ((back / deep)**2 - 1))) / m


# The foot of the mound: a flared leg in front (20 to 95 degrees), a round lobe on the left (140 to 200).
ground = table((-150, 0.60), (-120, 0.58), (-90, 0.66), (-60, 0.57), (-30, 0.60), (0, 0.57), (15, 0.56), (24, 0.62),
               (32, 0.87), (38, 0.94), (46, 0.965), (55, 0.86), (66, 0.81), (77, 0.75), (87, 0.735), (92, 0.62), (98, 0.52),
               (110, 0.505), (122, 0.505), (134, 0.52), (143, 0.65), (152, 0.73), (162, 0.79), (173, 0.80), (184, 0.76),
               (196, 0.66))
# Height of the lip: lowest in front, rising to the peak at the back.
lip = table((-180, 0.98), (-150, 1.02), (-125, 1.09), (-110, 1.15), (-98, 1.29), (-90, 1.32), (-83, 1.31), (-70, 1.17),
            (-50, 1.10), (-25, 1.05), (0, 0.98), (40, 0.90), (90, 0.86), (140, 0.90))
TONGUE = np.array([-0.035, -0.40, 0.19])  # the round tongue in the pool: x, z, radius


def outer(a):
    """From the axis to the outside of the lip."""
    return oval(a, 0.545, 0.42, 0.045) + 0.02 * bump(a, -8, 14)


def inner(a):
    """From the axis to the edge of the pool, into which a tongue runs down from the peak."""
    c, s = np.cos(np.radians(a)), np.sin(np.radians(a))
    along = c * TONGUE[0] + s * TONGUE[1]
    gap = along**2 - TONGUE[0]**2 - TONGUE[1]**2 + TONGUE[2]**2
    tongue = np.where((gap > 0) & (along > 0), along - np.sqrt(np.maximum(gap, 0)), 9)
    pool = oval(a, 0.405, 0.30, 0.04)
    return -0.02 * np.log(np.exp(-pool / 0.02) + np.exp(-tongue / 0.02))  # the nearer, with a soft corner


def skin(a, height):
    """From the axis to the mound's wall below the lip."""
    neck = outer(a) - 0.045
    t = np.clip(height / (lip(a) - 0.12), 0, 1)
    around = (a + 180) % 360 - 180
    lobe = np.exp(-(((a - 168) % 360 + 180) % 360 - 180)**4 / 31.0**4)
    # The leg is wide at the foot and a narrow ridge above, steeper on the side toward the staples.
    leg = np.exp(-((around - 57) / np.where(around > 57, 6 + 36 * (1 - t), 18 + 38 * (1 - t)))**4)
    flare = (1 - t)**1.25 * leg
    swell = np.sqrt(np.clip(1 - (t / 0.64)**2.2, 0, 1)) * (1 + 0.10 * np.sin(np.pi * np.clip(t / 0.4, 0, 1)))
    crease = np.sin(np.pi * np.clip(t / 0.85, 0, 1))**0.7 * (
        0.045 * np.exp(-((around - 140 + 14 * t) / 7)**2) + 0.045 * np.exp(-((around - 90 + 26 * t) / 6)**2))
    grain = 0.003 * np.sin(np.radians(a) * 17 + 3 * np.sin(5 * height)) + 0.002 * np.sin(np.radians(a) * 31 + 7 * height)
    plain = (1 - t)**1.7 * (1 - np.exp(-((around - 58) / 40)**4))
    spread = np.maximum(flare, plain) * (1 - lobe) + swell * lobe
    return neck + (ground(a) - neck) * spread + 0.06 * leg * np.sin(np.pi * t) - crease + grain


def ring(distance, height, a=bearings):
    a, height = np.asarray(a, float), np.broadcast_to(height, np.shape(a))
    return axis + np.stack([distance * np.cos(np.radians(a)), height, distance * np.sin(np.radians(a))], -1)


def rings(name, material, loops):
    """A skin through rings of equal size, from the outside in."""
    vertices, faces = np.concatenate(loops), np.array(ring_faces(len(loops), len(loops[0])))
    a, b, c = np.moveaxis(vertices[faces], 1, 0)
    normal = np.cross(b - a, c - a)
    if normal[:, 1].sum() + ((a - axis) * normal)[:, [0, 2]].sum() < 0:
        faces = faces[:, ::-1]
    model.add(name, material, vertices, faces)


def wall(x, y, out=0.0):
    """The point `out` tiles in front of the mound's wall behind a pixel."""
    z = np.linspace(1.0, -0.2, 1500)
    low, step = at(x, y, 0) - axis, at(x, y, 1) - at(x, y, 0)
    ray = low + ((z - low[2]) / step[2])[:, None] * step
    a = np.degrees(np.arctan2(ray[:, 2], ray[:, 0]))
    inside = np.hypot(ray[:, 0], ray[:, 2]) <= skin(a, ray[:, 1]) + out
    return axis + ray[int(np.argmax(inside))]


# --- mound and lip -----------------------------------------------------------------------
top = lip(bearings)
grain = 0.004 * np.sin(np.radians(bearings) * 9) + 0.003 * np.sin(np.radians(bearings) * 16 + 1)
steps = np.r_[0, 0.02, np.linspace(0.05, 0.97, 26), 1]
rings("mound", "clay", [ring(skin(bearings, t * (top - 0.12)) - (0.012 if t == 0 else 0), t * (top - 0.12)) for t in steps])
edge, hole = outer(bearings), inner(bearings)
crest = edge * 0.52 + hole * 0.48 + 0.10 * bump(bearings, -90, 20)  # the peak stands on the outside of the lip
crest = np.minimum(crest, edge - 0.05)
ridge = 0.05 * bump(bearings, -94, 20)  # the tongue's back, between two hollows
hollow = 0.10 * bump(bearings, -66, 11) + 0.05 * bump(bearings, -124, 12)
rings("lip", "clay_light", [
    ring(edge - 0.050, top - 0.135), ring(edge - 0.018, top - 0.125), ring(edge + 0.002 + grain, top - 0.095),
    ring(edge + 0.006 + grain, top - 0.055), ring(edge - 0.010 + grain, top - 0.022),
    ring((edge + crest) / 2, top - 0.002 + grain), ring(crest, top + 0.004 + grain),
    ring(crest * 0.75 + hole * 0.25, top * 0.93 + POOL * 0.07 - 0.004 - hollow * 0.5 + grain),
    ring(crest * 0.45 + hole * 0.55, top * 0.62 + (POOL + 0.055) * 0.38 + ridge - hollow),
    ring(crest * 0.15 + hole * 0.85, top * 0.22 + (POOL + 0.05) * 0.78 + ridge * 0.9 - hollow * 0.5),
    ring(hole + 0.004, np.full(SIDES, POOL + 0.035) + ridge * 0.3), ring(hole, np.full(SIDES, POOL + 0.022))])
rings("pool_edge", "clay_dark", [ring(hole, np.full(SIDES, POOL + 0.022)), ring(hole - 0.008, np.full(SIDES, POOL + 0.005)),
                                 ring(hole - 0.012, np.full(SIDES, POOL - 0.06))])
rings("liquid", "team", [ring((hole + 0.02) * t, np.full(SIDES, POOL + 0.006 * (1 - t))) for t in (1, 0.66, 0.33, 0)])

# --- creases -----------------------------------------------------------------------------
groove = np.arange(15, 166, 3.0)  # under the lip, in front
model.tube("crease", "clay_dark", ring(outer(groove) - 0.040, lip(groove) - 0.142, groove),
           0.017 * np.sin(np.linspace(0.05, np.pi - 0.05, len(groove)))**0.5, 8)
CREASES = (
    (((228, 548), (245, 600), (275, 670), (330, 750)), 0.020),
    (((650, 622), (622, 690), (592, 760), (540, 818)), 0.020),
    (((732, 552), (752, 575), (772, 602)), 0.009))
for path, size in CREASES:
    path = np.array([wall(x, y, -0.006) for x, y in spline(path, 6, closed=False)])
    model.tube("crease", "clay_dark", path, size * np.sin(np.linspace(0.1, np.pi - 0.1, len(path))), 8)
cracks = np.random.default_rng(6)
for degrees in np.arange(-172, 180, 13.0):  # fine cracks across the lip
    a = degrees + cracks.uniform(-4, 4) + np.array([0, 0.5, 1.0, 1.5]) * cracks.uniform(-2, 2)
    e, c, h = outer(a), outer(a) * 0.52 + inner(a) * 0.48, lip(a)
    if abs(degrees + 92) < 30:
        continue
    path = [ring(d, y, b) for b, d, y in zip(a, (e[0] + 0.003, e[1] - 0.012, (e[2] + c[2]) / 2, c[3]),
                                             (h[0] - 0.06, h[1] - 0.022, h[2] - 0.004, h[3] + 0.001))]
    model.tube("crack", "clay", spline(path, 4, closed=False), 0.007 * np.sin(np.linspace(0.1, np.pi - 0.1, 13)), 5)

# --- iron staples down the front ---------------------------------------------------------
STAPLES = (((400, 588), (475, 607), (552, 594), 0.040), ((398, 640), (470, 662), (548, 644), 0.042),
           ((372, 682), (420, 700), (474, 704), 0.040), ((437, 746), (500, 742), (552, 724), 0.040),
           ((398, 770), (440, 784), (492, 782), 0.040))
for i, (start, middle, end, size) in enumerate(STAPLES):
    a, b, c = (wall(*pixel, 0.016) for pixel in (start, middle, end))
    t = np.linspace(0, 1, 15)[:, None]
    path = a * (1 - t)**2 + (2 * b - (a + c) / 2) * 2 * t * (1 - t) + c * t**2  # one smooth bow through all three
    girth = size * np.sin(np.linspace(0.03, np.pi - 0.03, len(path)))**0.4
    model.tube("staple", "iron", path, girth, 12)
    for t in ((0.3, 0.6) if i in (1, 2, 4) else (0.5,)):  # worn, bright patches
        spot = path[int(t * (len(path) - 1))]
        model.ellipsoid("staple_glint", "iron_light", spot + [0, 0.016, 0.022], (0.042, 0.014, 0.016), 7)

# --- clods round the back ----------------------------------------------------------------
for degrees, size, seed in ((-28, 0.075, 3), (-62, 0.06, 5), (-118, 0.07, 8), (-142, 0.085, 9)):
    model.boulder("clod", "clay_dark", ring(ground(degrees) + 0.0, 0, degrees), (size, size * 0.8, size), seed)

model.save(HERE / "hosp0b0.glb")
