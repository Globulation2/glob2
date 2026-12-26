#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""School level 2 (school1b0), modelled by hand from its HD sprite.

`at(x, y, height)` takes a pixel of the 256 px HD sprite enlarged to 1024 px, and a
height in map tiles, so a part moves by pointing at a new place in the art. The dome is
a tent of cloth sagging between ribs; the round glass in its opening is the front lens
of a telescope. The back is invented. README.md beside this file has the steps.

    python content-src/gfx/authored/buildings/school1b0.py    # rewrites school1b0.glb
"""
import sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[3] / "tools/artwork"))
from building_mesh import Model, SpriteView, ring_faces, spline, unit  # noqa: E402

at = SpriteView(1024, tiles=2)
model = Model("school_level_2", {
    "wood": ((150, 126, 114), 0.8),
    "wood_light": ((184, 162, 150), 0.75),
    "wood_dark": ((104, 78, 70), 0.9),
    "web": ((92, 92, 94), 0.6),
    "team": ((60, 205, 85), 0.5),
    "black": ((10, 10, 12), 0.9),
    "glass": ((150, 180, 236), 0.1),
    "glass_pale": ((206, 222, 246), 0.1),
    "copper": ((190, 92, 30), 0.4),
    "bell": ((212, 212, 214), 0.3),
})
UP = np.array([0.0, 1, 0])
axis = at(480, 786)  # the middle of the building, on the ground


def away(degrees):
    """Direction from the middle: 0 faces the viewer, 90 the right."""
    a = np.radians(degrees)
    return np.array([np.sin(a), 0, np.cos(a)])


def polar(degrees, radius, height):
    return axis + away(degrees) * radius + UP * height


# --- arcaded base -------------------------------------------------------------------------
RIM = 0.80        # height of the ring the dome stands on
FOOT = 0.57       # radius of the base, to its corners
COLUMNS = [6, 48, 92, 137, 182, 227, 272, 318]  # corners, in degrees; the back ones are invented


def beam(name, material, a, b, width, height):
    """A square timber between two points."""
    side = unit(np.cross(b - a, UP)) * width
    ends = [[p + side + UP * height, p - side + UP * height, p - side - UP * height, p + side - UP * height] for p in (a, b)]
    model.loft(name, material, *ends)


model.lathe("base_floor", "wood_dark", axis, [(0, 0.05), (0.47, 0.05), (0.49, 0.0), (0, 0.0)], 32)
model.lathe("base_drum", "web", axis, [(0.42, 0.03), (0.45, 0.3), (0.52, 0.72), (0.4, 0.76)], 48)
for degrees, following in zip(COLUMNS, COLUMNS[1:] + [COLUMNS[0] + 360]):
    corner, other = polar(degrees, FOOT, 0), polar(following, FOOT, 0)
    outward, middle = away(degrees), (corner + other) / 2
    beam("plinth", "wood", corner + UP * 0.055, other + UP * 0.055, 0.045, 0.055)
    beam("plinth_edge", "wood_light", corner + UP * 0.12, other + UP * 0.12, 0.03, 0.014)
    # a column: block foot, knotted shaft, flared head
    turn = -np.radians(degrees)
    c, s = np.cos(turn), np.sin(turn)

    def square(half, height, shift=0.0):
        return [corner + outward * shift + UP * height + np.array([c * x - s * z, 0, s * x + c * z]) * half
                for x, z in ((1, 1), (1, -1), (-1, -1), (-1, 1))]

    model.loft("column_foot", "wood", square(0.072, 0), square(0.064, 0.14))
    model.loft("column_foot", "wood_light", square(0.074, 0.14), square(0.05, 0.19))
    shaft = [corner + outward * d + UP * h for d, h in ((0, 0.16), (-0.012, 0.32), (0, 0.46), (0.035, 0.64),
                                                        (0.08, RIM - 0.02))]
    model.tube("column", "wood", spline(shaft, 4, closed=False), np.interp(np.linspace(0, 1, 17), (0, 0.3, 0.55, 1),
                                                                         (0.05, 0.038, 0.045, 0.065)), 8, smooth=False)
    model.ellipsoid("column_knot", "wood_light", corner + UP * 0.47 + outward * 0.025, (0.052, 0.05, 0.052), 6)
    model.ellipsoid("column_knot", "wood_light", corner + UP * 0.235 + outward * 0.02, (0.045, 0.03, 0.045), 5)
    # a round arch to the next column, with braces up to the ring
    along = (other - corner) / 2
    curve = [middle + along * 0.88 * np.cos(a) + UP * (0.20 + 0.40 * np.sin(a)) + unit(middle - axis) * 0.06 * np.sin(a)
             for a in np.linspace(0, np.pi, 17)]
    model.tube("arch", "wood", curve, 0.026, 7)
    model.tube("arch_edge", "wood_dark", np.array(curve) - unit(middle - axis) * 0.03, 0.03, 6)
    crown = curve[8]
    for bearing in ((degrees * 3 + following) / 4, (degrees + following * 3) / 4):
        top = polar(bearing, 0.63, RIM - 0.03)
        model.tube("brace", "wood", [crown, crown * 0.45 + top * 0.55 + UP * 0.02, top], [0.022, 0.017, 0.022], 6)
        low = curve[3 if bearing > (degrees + following) / 2 else 13]
        model.tube("brace", "wood_light", [low, top], [0.014, 0.018], 6)
model.lathe("rim", "wood", axis, [(0.50, 0.72), (0.61, 0.70), (0.665, 0.735), (0.675, 0.78), (0.65, 0.815), (0.60, 0.83),
                                  (0.5, 0.83)], 64)
turn = np.linspace(0, 360, 96, endpoint=False)
model.tube("rim_cord", "wood_light", [polar(t, 0.662 + 0.006 * np.cos(np.radians(t * 16)),
                                            0.80 + 0.006 * np.sin(np.radians(t * 16)))
                                      for t in turn], 0.02, 6, closed=True)

# --- dome: ten sagging panels between ribs, quilted in the art's pattern of stacked cubes -----------
PROFILE = spline([  # (radius, height) from the rim to the finial
    (0.63, 0.81), (0.68, 0.90), (0.70, 1.01), (0.685, 1.14), (0.64, 1.27), (0.555, 1.40), (0.445, 1.53),
    (0.34, 1.66), (0.255, 1.79), (0.19, 1.93), (0.145, 2.08), (0.118, 2.24)], 6, closed=False)
RIBS = [-150, -120, -90, -54, 0, 36, 84, 114, 150, 180, 210]  # degrees, in whole columns of the quilt
COLUMN = 6      # degrees
QUILT = 0.017   # how far a cube's corner stands out
OPENING = (0.36, 0.82)  # levels between which the panel over the telescope is cut away
LEVEL = np.linspace(0, 1, len(PROFILE))


def dome(degrees, level, out=0.0):
    """A point `level` (0 at the rim, 1 at the top) up the dome, moved `out` of it."""
    return polar(degrees, np.interp(level, LEVEL, PROFILE[:, 0]) + out, np.interp(level, LEVEL, PROFILE[:, 1]))


def sag(degrees, level):
    """How far the cloth hangs in between its two ribs."""
    k = min(int(np.searchsorted(RIBS, degrees, "right")) - 1, len(RIBS) - 2)
    width = RIBS[k + 1] - RIBS[k]
    return -0.001 * width * np.sin(np.pi * (degrees - RIBS[k]) / width) ** 0.8 * np.sin(np.pi * min(level * 1.2 + 0.1, 1))


# Going up, a row's height shrinks with the radius, so the cubes keep their shape.
climb = np.linalg.norm(np.diff(PROFILE, axis=0), axis=1) / (PROFILE[1:, 0] + PROFILE[:-1, 0]) * 2
climb = np.r_[0, np.cumsum(climb)] / (np.radians(COLUMN) / np.cos(np.radians(30)))
for rib, following in zip(RIBS, RIBS[1:]):
    for low, high in ([(0, OPENING[0]), (OPENING[1], 1)] if rib == -54 else [(0, 1)]):
        columns, quilt = range(rib // COLUMN, following // COLUMN), []

        def corner(column, row):
            level = np.clip(np.interp(row + column / 2, climb, LEVEL), low, high)
            size = np.interp(level, LEVEL, PROFILE[:, 0])
            degrees = column * COLUMN
            return dome(degrees, level, sag(degrees, level) + QUILT * size * ((column - row) % 3 - 1))

        for column in columns:
            for row in range(int(-column / 2) - 3, int(climb[-1] - column / 2) + 3):
                a, b = corner(column, row), corner(column + 1, row)
                c, d = corner(column + 1, row + 1), corner(column, row + 1)
                quilt += [a, b, d, b, c, d]
        model.add("dome", "team", quilt, np.arange(len(quilt)).reshape(-1, 3), smooth=False)
        for level in {low, high} & set(OPENING):
            hem = [dome(d, level, sag(d, level)) for d in np.linspace(rib, following, 12)]
            model.tube("opening_hem", "wood_dark", hem, 0.017, 6)
    path = [dome(rib + 2.0 * np.sin(v * 9 + rib), v, 0.008) for v in np.linspace(0, 1, 40)]
    model.tube("rib", "wood_light", path, np.linspace(0.023, 0.014, 40), 7)
model.lathe("dome_lining", "black", axis, [(max(r - 0.075, 0.01), h) for r, h in PROFILE[::3]] + [(0, 2.2)], 48)

# --- horns where the ribs meet the ring and the shoulder: (degrees, level, tip, thickness) ----------------
for degrees, level, tip, thick in (
        (-152, 0.14, at(268, 250, 1.02), 0.052), (-120, 0.14, at(110, 380, 0.98), 0.062),
        (-90, 0.05, at(65, 577, 0.84), 0.054),
        (-72, 0.0, at(97, 704, 0.74), 0.054), (-54, 0.02, polar(-54, 0.74, 0.79), 0.05),
        (0, 0.0, polar(0, 0.70, 0.80), 0.05),
        (36, 0.02, polar(36, 0.74, 0.81), 0.062), (112, 0.15, at(872, 390, 1.05), 0.036),
        (148, 0.20, at(690, 210, 1.18), 0.048),
        (180, 0.2, polar(180, 0.84, 1.10), 0.05)):
    root = dome(degrees, level, -0.03)
    path = spline([root, root * 0.4 + tip * 0.6 - UP * abs(tip[1] - root[1]) * 0.3, tip], 5, closed=False)
    model.tube("horn", "wood", path, np.linspace(thick * 0.75, thick, 11), 8, smooth=False)
    model.ellipsoid("horn_tip", "wood_light", tip, thick * 1.06, 5, smooth=False)
for start, end in ((-150, -120), (150, 180), (180, 210)):  # cords slung between the back horns
    model.tube("dome_cord", "wood", [dome(start + (end - start) * u, 0.62 - 0.14 * np.sin(np.pi * u), 0.01)
                                     for u in np.linspace(0, 1, 12)], 0.016, 6)

# --- finial: a ring of thorns round a team-coloured gem, facing the viewer --------------------------------
gem = at(465, 140, 2.40)
face = unit(np.array([0.0, 0.62, 0.78]))
right = np.array([1.0, 0, 0])
over = np.cross(face, right)
circle = np.linspace(0, 2 * np.pi, 40, endpoint=False)
spokes = np.cos(circle)[:, None] * right + np.sin(circle)[:, None] * over
top = polar(0, 0, 2.18)
model.tube("finial_neck", "wood", [top, top * 0.5 + gem * 0.5, gem - face * 0.04], [0.125, 0.105, 0.09], 12)
model.tube("finial_ring", "wood_light", gem + spokes * 0.112, 0.034 + 0.005 * np.cos(circle * 7), 9, closed=True)
model.ellipsoid("gem", "team", gem, 0.088, 14)
for degrees, long, thick in ((125, 0.10, 0.026), (58, 0.08, 0.022), (178, 0.11, 0.026), (222, 0.115, 0.032),
                             (18, 0.09, 0.014),
                             (-14, 0.105, 0.013), (-42, 0.10, 0.03), (90, 0.03, 0.02)):
    a = np.radians(degrees)
    spoke = np.cos(a) * right + np.sin(a) * over
    root = gem + spoke * 0.115
    model.tube("thorn", "wood", [root, root + spoke * long * 0.6, root + spoke * long + over * 0.012],
               [thick * 1.2, thick, thick * 0.55], 7)
for degrees in (-54, 0, 36, 84, 150, 210):  # claws holding the ring to the ribs
    model.tube("finial_claw", "wood", [dome(degrees, 0.86, 0.005), dome(degrees, 1, 0.012),
                                       gem - face * 0.05 + away(degrees) * 0.09],
               [0.014, 0.021, 0.026], 7)

# --- telescope in the opening -----------------------------------------------------------------------------
lens = at(337, 551, 1.62)
aim = unit(np.array([-0.46, 0.78, 0.53]))
across = unit(np.cross(UP, aim))
rise = np.cross(aim, across)
wheel = np.cos(circle)[:, None] * across + np.sin(circle)[:, None] * rise
LENS = 0.200  # radius
model.tube("telescope", "copper", [lens - aim * 0.62, lens - aim * 0.3, lens - aim * 0.02], [0.15, 0.17, 0.185], 32)
model.tube("telescope_band", "wood_dark", lens - aim * 0.17 + wheel * 0.178, 0.014, 6, closed=True)
model.tube("lens_ring", "black", lens + wheel * LENS, 0.018, 8, closed=True)


def disc(name, material, middle, radius, bulge):
    """A shallow glass cap facing along `aim`."""
    rings = [middle + wheel * radius * r + aim * bulge * (1 - r * r) for r in (1, 0.75, 0.5, 0.25, 0.001)]
    model.add(name, material, np.concatenate(rings), np.array(ring_faces(5, 40))[:, ::-1])


disc("lens", "glass", lens, LENS, 0.03)
disc("lens_shine", "glass_pale", lens - across * 0.035 + rise * 0.045 + aim * 0.012, 0.128, 0.022)
shine = lens - across * 0.075 + rise * 0.05 + aim * 0.042
for a, b in (((-1, -0.7), (-0.8, 1)), ((0.7, -1), (0.9, 0.8)), ((-1.7, 0.6), (1.1, 0.7)), ((-1.4, -0.5), (1, -0.6))):
    p, q = (shine + across * u * 0.032 + rise * v * 0.042 for u, v in (a, b))
    model.tube("lens_mark", "web", [p, q], 0.0035, 5)

# --- the claw-footed buttress, front left --------------------------------------------------------------------
path = [at(255, 760, 0.76), at(225, 860, 0.58), at(262, 935, 0.36), at(290, 1000, 0.14), at(297, 1030, 0.045)]
model.tube("buttress", "wood", spline(path, 5, closed=False), np.linspace(0.038, 0.045, 21), 8, smooth=False)
model.ellipsoid("buttress_foot", "wood_light", at(297, 1022, 0.05), (0.062, 0.05, 0.055), 6, smooth=False)
model.tube("buttress_spur", "wood", [at(300, 915, 0.42), at(258, 935, 0.42), at(222, 932, 0.44)], [0.045, 0.04, 0.02], 7,
           smooth=False)
model.tube("buttress_spur", "wood_light", [at(262, 935, 0.38), at(248, 965, 0.34)], [0.035, 0.02], 7, smooth=False)
model.tube("buttress_bough", "wood", spline([at(250, 940, 0.4), at(340, 890, 0.56), at(420, 855, 0.76)], 6, closed=False),
           0.026, 7)

# --- the shelf on the right and its fan of struts ------------------------------------------------------------
shelf = [at(790, 606, 0.80), at(850, 611, 0.80), at(908, 620, 0.80)]
model.tube("shelf", "wood", shelf, [0.062, 0.058, 0.03], 7, smooth=False)
model.tube("shelf_edge", "wood_light", [p + UP * 0.045 for p in shelf], [0.03, 0.028, 0.012], 6, smooth=False)
for x, y, height, bend, thick in ((735, 895, 0.42, 0.05, 0.04), (800, 800, 0.34, 0.03, 0.036), (842, 800, 0, 0.02, 0.032),
                                  (690, 830, 0.72, 0.04, 0.036)):
    foot, head = at(x, y, height), at(880, 630, 0.78)
    model.tube("shelf_strut", "wood", spline([foot, (foot + head) / 2 + away(60) * bend, head], 6, closed=False), thick,
               7, smooth=False)
model.tube("shelf_post", "wood", [polar(92, 0.58, 0.05), polar(92, 0.65, 0.4), polar(90, 0.72, 0.78)],
           [0.045, 0.036, 0.045], 7, smooth=False)

# --- white bells hung in a row from a cord round the right -----------------------------------------------------
RAIL = 0.74
bells = ((712, 946, 0.44, 0.058), (757, 913, 0.45, 0.056), (801, 882, 0.45, 0.052), (849, 842, 0.45, 0.053),
         (879, 805, 0.45, 0.05),
         (929, 716, 0.50, 0.050))
hooks = []
for x, y, height, size in bells:
    bell = at(x, y, height)
    model.ellipsoid("bell", "bell", bell, (size, size * 1.12, size), 10)
    model.ellipsoid("bell_cap", "black", bell + UP * size * 1.08, (size * 0.24, size * 0.16, size * 0.24), 5)
    slit = [bell + unit(np.array([0.1, np.sin(a), np.cos(a)])) * size * (1.0 + 0.1 * np.sin(a))
            for a in np.radians((85, 70, 55, 40))]
    model.tube("bell_slot", "black", slit, [size * 0.17, size * 0.16, size * 0.13, size * 0.08], 6)
    hooks.append([bell[0], RAIL, bell[2]])
    model.tube("bell_string", "black", [bell + UP * size, hooks[-1]], 0.0055, 5)
rail = [polar(40, 0.66, 0.77), *hooks[:5], shelf[-1]]
model.tube("bell_rail", "wood_dark", spline(rail, 5, closed=False), 0.013, 6)
model.tube("bell_rail", "wood_dark", [shelf[-1], hooks[5]], 0.012, 6)
for hook in hooks[1:5:2]:
    inner = axis + (np.array(hook) - axis) * [0.8, 0, 0.8] + UP * 0.77
    model.tube("bell_arm", "wood", [inner, hook], [0.022, 0.013], 6)

model.save(HERE / "school1b0.glb")
