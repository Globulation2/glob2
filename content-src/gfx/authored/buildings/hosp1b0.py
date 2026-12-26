#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Hospital level 2 (hosp1b0), modelled by hand from its HD sprite.

`at(x, y, height)` takes a pixel of the HD sprite enlarged to 1024 px wide, and a height
in map tiles. Two more helpers work from the pool's axis: `above(x, y, z)` gives the point
behind a pixel that lies `z` tiles in front of the axis, `wall(x, y, out)` the point of the
outer wall behind a pixel. The back is invented: the sprite does not show it.

    python content-src/gfx/authored/buildings/hosp1b0.py    # rewrites hosp1b0.glb
"""
import sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[3] / "tools/artwork"))
from building_mesh import Model, SpriteView, ring_faces, spline, unit  # noqa: E402

at = SpriteView(1024, tiles=2)
model = Model("hospital_level_2", {
    "pale": ((236, 214, 206), 0.7),
    "rose": ((196, 160, 148), 0.8),
    "clay": ((158, 120, 108), 0.85),
    "dark": ((92, 58, 52), 0.95),
    "team": ((18, 122, 34), 0.25),
})
UP, EAST, SOUTH = np.eye(3)[1], np.eye(3)[0], np.eye(3)[2]

RIM = 0.80    # height of the pool's rim
WALL = 0.70   # height of the outer wall
POOL = 0.70   # height of the liquid
SIDES = 144   # points around the wall
axis = at(491, 657, RIM) * [1, 0, 1]
rng = np.random.default_rng(3)


def turn(degrees):
    """Unit direction from the axis: 0 is right, 90 toward the viewer."""
    a = np.radians(degrees)
    return np.array([np.cos(a), 0, np.sin(a)])


def above(x, y, z):
    """The point behind a pixel that lies z tiles in front of the pool's axis."""
    low, rise = at(x, y, 0), at(x, y, 1) - at(x, y, 0)
    return low + (axis[2] + z - low[2]) / rise[2] * rise


# --- outer wall --------------------------------------------------------------------------
OUTLINE = [  # its top edge, clockwise from the back left; angular at the sides, round in front
    (300, 415), (375, 375), (470, 350), (560, 345), (650, 375), (712, 385), (768, 420), (800, 540), (812, 690),
    (775, 800), (700, 872), (610, 910), (500, 926), (400, 918), (300, 875), (215, 805), (130, 745), (112, 670),
    (155, 600)]
trace = np.array([at(x, y, WALL) for x, y in OUTLINE]) - axis
trace_angle = np.arctan2(trace[:, 2], trace[:, 0])
trace_order = np.argsort(trace_angle)


def reach(angle, height):
    """From the axis to the wall, which spreads toward the foot."""
    fine = np.linspace(0, 1, 13)
    # Straight stretches between the traced corners.
    points = trace[trace_order][:, [0, 2]]
    line = np.concatenate([p + (q - p) * fine[:-1, None] for p, q in zip(points, np.roll(points, -1, 0))])
    bearing = np.arctan2(line[:, 1], line[:, 0])
    order = np.argsort(bearing)
    spread = 0.07 * (1 - np.clip(height / WALL, 0, 1))**1.5
    return np.interp(angle, bearing[order], np.hypot(*line[order].T), period=2 * np.pi) + spread


def around(height, extra=0.0, scale=1.0):
    a = np.linspace(-np.pi, np.pi, SIDES, endpoint=False)
    r = (reach(a, height) + extra) * scale
    return axis + np.stack([r * np.cos(a), 0 * a + height, r * np.sin(a)], 1)


def wall(x, y, out=0.0):
    """The point `out` tiles in front of the wall behind a pixel."""
    z = np.linspace(0.95, -0.2, 1200)
    low, high = above(x, y, z[0]) - axis, above(x, y, z[-1]) - axis
    ray = low + (high - low) * ((z - z[0]) / (z[-1] - z[0]))[:, None]
    inside = np.hypot(ray[:, 0], ray[:, 2]) <= reach(np.arctan2(ray[:, 2], ray[:, 0]), ray[:, 1]) + out
    return axis + ray[int(np.argmax(inside))]


def rings(name, material, *loops, smooth=True):
    """A closed skin through rings of equal size."""
    model.solid(name, material, np.concatenate(loops), ring_faces(len(loops), len(loops[0])), smooth)


def stone(name, material, bottom, top, bevel=0.018):
    """A block between two convex outlines with worn upper edges."""
    bottom, top = np.array(bottom, float), np.array(top, float)
    middle = top.mean(0)
    shoulder = top + unit(bottom - top) * bevel
    lid = top + unit(middle - top) * bevel
    model.loft(name, material, bottom, shoulder)
    model.loft(name, material, shoulder, lid)


def pillar(name, material, foot, head, half_foot, half_head, spin=0.0, bevel=0.012):
    """A four-sided post from one point to another; `half_*` are (across, deep)."""
    c, s = np.cos(np.radians(spin)), np.sin(np.radians(spin))
    across, deep = np.array([c, 0, s]), np.array([-s, 0, c])
    outlines = [[np.asarray(p) + across * w * i + deep * d * j for i, j in ((1, 1), (1, -1), (-1, -1), (-1, 1))]
                for p, (w, d) in ((foot, half_foot), (head, half_head))]
    stone(name, material, *outlines, bevel)


rings("wall", "clay", around(0), around(0.06), around(0.09, -0.012), around(0.35), around(WALL - 0.08, -0.004))
rings("wall_foot", "rose", around(0, 0.035), around(0.05, 0.035), around(0.08, 0.01), around(0.09, -0.03))
rings("coping", "rose", around(WALL - 0.09, -0.02), around(WALL - 0.08, 0.012), around(WALL - 0.01, 0.014),
      around(WALL + 0.012, -0.01), around(WALL + 0.02, -0.06),
      axis + 0.54 * np.array([turn(a) for a in np.linspace(-180, 180, SIDES, endpoint=False)]) + UP * (WALL + 0.02))


def sector(start, end, near, far, height):
    """Outline of a slab between two bearings; `near` and `far` map radians to distances from the axis."""
    a, b = np.radians((start, end))
    return [axis + UP * height + turn(d) * f(t) for d, t, f in
            ((start, a, far), (end, b, far), (end, b, near), (start, a, near))]


# Rough masonry on the wall, except behind the windows, and flagstones on top.
SHADES = ("rose", "pale", "clay", "rose", "rose", "pale")
for course, (low, high) in enumerate(((0.10, 0.25), (0.265, 0.42), (0.435, 0.595))):
    start = -207.0 + course * 4
    while start < 26:
        end = min(start + rng.uniform(8, 15), 30)
        proud = rng.uniform(0.006, 0.026)
        slab = [sector(start + 0.5, end - 0.5, lambda t, h=h: reach(t, h) - 0.05, lambda t, h=h, d=d: reach(t, h) + d, h)
                for h, d in ((low, proud), (high + rng.uniform(-0.02, 0), proud * 0.8))]
        stone("masonry", SHADES[rng.integers(6)], *slab, 0.012)
        start = end
start = -180.0
while start < 178:
    end = min(start + rng.uniform(9, 17), 180)
    if not 20 < start < 150:
        slab = [sector(start + 0.4, end - 0.4, lambda t: 0.57, lambda t, d=d: max(reach(t, WALL) - d, 0.58), h)
                for h, d in ((WALL, 0.0), (WALL + 0.02 + rng.uniform(0.008, 0.035), 0.015))]
        stone("flagstone", SHADES[rng.integers(6)], *slab, 0.012)
    start = end

# --- pool: a ring of worn stones, an inner lip and the liquid ----------------------------
STONES = 24
for i in range(STONES):
    middle = 360 * (i + 0.5) / STONES
    if 40 < middle < 72:  # broken away in front of the stone face
        continue
    half, lift, push = 180 / STONES - 0.55, rng.uniform(-0.008, 0.012), rng.uniform(-0.008, 0.008)
    outlines = []
    for r0, r1, h in ((0.475, 0.58 + push, WALL + 0.02), (0.485, 0.565 + push, RIM + lift)):
        corners = [(r1, -half), (r1, half), (r0, half), (r0, -half)]
        outlines.append([axis + turn(middle + d) * r + UP * h for r, d in corners])
    stone("rim_stone", "pale" if i % 5 else "rose", *outlines)
model.lathe("rim_lip", "clay", axis, [(0.52, WALL - 0.05), (0.525, RIM - 0.035), (0.50, RIM - 0.012), (0.465, RIM - 0.008),
                                      (0.445, RIM - 0.03), (0.44, POOL - 0.05)], 96)
model.lathe("rim_band", "clay", axis, [(0.54, WALL - 0.01), (0.592, WALL), (0.592, WALL + 0.035),
                                       (0.54, WALL + 0.045)], 96)
model.lathe("liquid", "team", axis, [(0, POOL - 0.04), (0.448, POOL - 0.04), (0.448, POOL),
                                      (0.2, POOL + 0.004), (0, POOL + 0.005)], 96)

# --- front: three windows between leaning ribs -------------------------------------------
WINDOWS = (
    [(300, 915), (335, 910), (357, 935), (360, 970), (368, 1005), (352, 1025), (318, 1012), (285, 985), (279, 945)],
    [(445, 940), (480, 925), (505, 940), (518, 985), (524, 1030),
     (512, 1064), (465, 1069), (420, 1056), (411, 1018), (415, 970)],
    [(630, 930), (655, 910), (680, 920), (691, 955), (685, 1000), (655, 1030), (620, 1040), (608, 1010), (612, 965)])
for outline in WINDOWS:
    outline = np.array(spline(outline, 5))
    middle = outline.mean(0)

    def grown(size, out):
        """The outline enlarged about its middle, kept below the rim."""
        ring = np.array([wall(x, y, out) for x, y in middle + (outline - middle) * size])
        ring[:, 1] = np.minimum(ring[:, 1], RIM - 0.09)
        return ring

    rings("window_frame", "rose", *(grown(*ring) for ring in (
        (1.34, -0.02), (1.32, 0.03), (1.22, 0.055), (1.06, 0.05), (1.0, 0.035), (0.98, -0.01))))
    rings("window", "team", *(grown(*ring) for ring in ((1.03, -0.02), (1.02, 0.012), (0.6, 0.024), (0.02, 0.028))))
RIBS = (
    (((236, 905), (252, 960), (290, 1040), (330, 1085)), 0.04),
    (((372, 905), (392, 960), (392, 1030), (375, 1105)), 0.044),
    (((540, 912), (572, 960), (582, 1030), (584, 1095)), 0.044),
    (((712, 880), (722, 960), (690, 1040), (615, 1100)), 0.045))
for path, size in RIBS:
    path = spline([wall(x, y, 0.03) for x, y in path], 6, closed=False)
    girth = size * np.interp(np.linspace(0, 1, len(path)), [0, 0.6, 1], [0.7, 1, 1.3])
    model.tube("rib", "pale", path, girth, 7, smooth=False)
model.ellipsoid("rib_knob", "rose", wall(582, 1085, 0.06), 0.032, 7, smooth=False)

# --- stone face and post on the broken rim -----------------------------------------------
face = axis + turn(74) * 0.485 + UP * (RIM + 0.0)
model.ellipsoid("face", "rose", face, (0.10, 0.065, 0.065), 9, smooth=False)
for side in (-1, 1):
    model.ellipsoid("face_eye", "dark", face + [side * 0.034, 0.045, 0.036], 0.017, 6)
a = np.linspace(0.15, np.pi - 0.15, 13)
model.tube("face_jaw", "pale", face + np.stack([0.088 * np.cos(a), 0.035 - 0.05 * np.sin(a), 0.045 + 0.045 * np.sin(a)], 1),
           np.interp(np.linspace(0, 1, 13), [0, 0.5, 1], [0.008, 0.024, 0.008]), 8)
post = axis + turn(62) * 0.53
pillar("post", "clay", post + UP * 0.62 + turn(62) * 0.06, post + UP * (RIM + 0.05), (0.05, 0.06), (0.047, 0.055), -20)
for degrees, h in ((52, 0.0), (43, 0.012)):  # planks that bridge the gap
    spot = axis + turn(degrees) * 0.53
    pillar("rim_plank", "pale", spot + UP * (WALL - 0.05), spot + UP * (RIM - 0.02 + h),
           (0.07, 0.038), (0.066, 0.034), degrees)

# --- turret, front right -----------------------------------------------------------------
turret = axis + [0.56, 0, 0.23]
pillar("turret_foot", "rose", turret + [0.03, 0, 0.05], turret + [0.0, 0.40, 0.02], (0.17, 0.15), (0.125, 0.10), 12, 0.06)
apron = spline([turret + p for p in ((-0.09, 0.05, 0.19), (0.13, 0.05, 0.235), (0.13, 0.20, 0.21), (0.06, 0.29, 0.17),
                                     (-0.05, 0.27, 0.15), (-0.10, 0.17, 0.165))], 4)
apron_middle = apron.mean(0)
rings("turret_apron", "pale", apron - SOUTH * 0.05, apron, apron_middle + (apron - apron_middle) * 0.8 + SOUTH * 0.025,
      apron_middle + (apron - apron_middle) * 0.01 + SOUTH * 0.03)
pillar("turret_shaft", "pale", turret + UP * 0.34, turret + UP * 0.80, (0.10, 0.085), (0.09, 0.08), 12)
for x in (-0.055, 0.045):
    pillar("turret_strip", "clay", turret + [x, 0.36, 0.085], turret + [x * 0.9, 0.78, 0.078],
           (0.014, 0.012), (0.012, 0.01), 12)
pillar("turret_collar", "rose", turret + UP * 0.76, turret + UP * 0.83, (0.105, 0.09), (0.12, 0.105), 12)
pillar("turret_cap", "pale", turret + UP * 0.82, turret + UP * 0.92, (0.135, 0.12), (0.095, 0.075), 12, 0.025)

# --- wings: buttresses down to the ground, right and left --------------------------------
right_wing = [[(0.52, 0, 0.27), (0.96, 0, 0.27), (0.97, 0, 0.0), (0.88, 0, -0.18), (0.52, 0, -0.22)],
              [(0.52, 0.66, 0.20), (0.93, 0.43, 0.22), (0.92, 0.44, 0.03), (0.80, 0.56, -0.12), (0.52, 0.68, -0.18)]]
stone("wing", "clay", *(axis + np.array(level) for level in right_wing), 0.03)
pillar("wing_panel", "pale", axis + [0.855, 0.02, 0.265], axis + [0.85, 0.39, 0.225], (0.10, 0.03), (0.085, 0.025))
pillar("wing_edge", "rose", axis + [0.965, 0, 0.20], axis + [0.93, 0.47, 0.17], (0.025, 0.08), (0.02, 0.06), 0)
left_wing = [[(-0.86, 0, 0.30), (-0.80, 0, 0.43), (-0.38, 0, 0.50), (-0.34, 0, 0.10), (-0.66, 0, 0.0)],
             [(-0.85, 0.44, 0.30), (-0.76, 0.40, 0.38), (-0.42, 0.34, 0.45), (-0.36, 0.50, 0.12), (-0.62, 0.52, 0.06)]]
stone("wing", "rose", *(axis + np.array(level) for level in left_wing), 0.025)
for x, y, height, half in ((-0.80, 0.385, 0.38, 0.055), (-0.67, 0.44, 0.17, 0.075), (-0.52, 0.465, 0.17, 0.05)):
    foot = axis + [x, 0, y]
    pillar("wing_panel", "pale", foot, foot + [0.01, height, -0.02], (half, 0.04), (half * 0.9, 0.03), 12)
beam = [axis + p for p in ((-0.84, 0.46, 0.30), (-0.70, 0.55, 0.17), (-0.56, 0.62, 0.10))]
model.tube("wing_beam", "pale", beam, 0.026, 6, smooth=False)
pillar("left_post", "pale", axis + [-0.565, 0.18, 0.40], axis + [-0.565, 0.75, 0.375], (0.028, 0.028), (0.026, 0.026))
pillar("left_post", "pale", axis + [-0.65, 0.25, 0.30], axis + [-0.67, 0.72, 0.24], (0.022, 0.025), (0.025, 0.03))

# --- left bastion and the braced wall behind it ------------------------------------------
bastion = [[(-0.79, 0.0, -0.02), (-0.70, 0.0, 0.24), (-0.46, 0.0, 0.30), (-0.44, 0.0, -0.18), (-0.70, 0.0, -0.18)],
           [(-0.74, 0.70, -0.02), (-0.66, 0.70, 0.14), (-0.47, 0.76, 0.17), (-0.46, 0.78, -0.14), (-0.65, 0.76, -0.15)]]
stone("bastion", "rose", *(axis + np.array(level) for level in bastion), 0.03)
pillar("bastion_slab", "pale", axis + [-0.55, 0.72, 0.03], axis + [-0.55, 0.80, 0.02], (0.075, 0.08), (0.06, 0.065), 0)
beams = (((445, 352), (372, 400), (312, 490), (240, 590)), ((330, 425), (260, 480), (205, 550), (155, 603)),
         ((452, 352), (402, 420), (380, 500)), ((700, 385), (735, 440), (762, 540), (790, 690)))
for i, path in enumerate(beams):
    path = spline([at(x, y, WALL + 0.05) for x, y in path], 5, closed=False)
    model.tube("beam", "rose" if i % 2 else "pale", path, 0.032, 6, flatten=UP if i < 3 else None, smooth=False)
RUBBLE = ((725, 405, 0.70, 0.075, 5), (745, 465, 0.71, 0.07, 6), (775, 610, 0.70, 0.055, 7), (362, 462, 0.76, 0.04, 8),
          (650, 415, 0.76, 0.06, 9), (440, 400, 0.72, 0.06, 10), (300, 445, 0.70, 0.05, 11))
for x, y, h, size, seed in RUBBLE:
    model.boulder("rubble", "rose" if seed % 2 else "clay", at(x, y, h), (size, size * 0.8, size), seed)

# --- bell tower, back --------------------------------------------------------------------
tower = axis + [0.165, 0, -0.71]
FACETS = 10


def drum(name, material, profile, turned=0.0, middle=tower):
    """A faceted, slightly uneven tower section: (radius, height) pairs from the bottom up."""
    a = np.linspace(0, 2 * np.pi, FACETS, endpoint=False) + turned
    loops = [middle + np.stack([r * np.cos(a), 0 * a + h, r * np.sin(a)], 1) for r, h in profile]
    loops = [np.tile(loops[0].mean(0), (FACETS, 1)), *loops, np.tile(loops[-1].mean(0), (FACETS, 1))]
    rings(name, material, *loops, smooth=False)


drum("tower_base", "clay", [(0.26, 0), (0.24, 0.3), (0.215, 0.72), (0.185, 0.80), (0.16, 0.84)])
drum("tower_shaft", "rose", [(0.15, 0.80), (0.135, 0.95), (0.125, 1.15)], 0.3)
drum("tower_neck", "pale", [(0.115, 1.14), (0.13, 1.17), (0.12, 1.24), (0.105, 1.27)])
drum("tower_neck", "rose", [(0.10, 1.26), (0.115, 1.32), (0.15, 1.37)], 0.3)
drum("tower_crown", "clay", [(0.14, 1.355), (0.172, 1.38), (0.182, 1.46), (0.17, 1.50)], 0.1)
drum("tower_crown", "pale", [(0.155, 1.49), (0.175, 1.505), (0.165, 1.545), (0.11, 1.57)], 0.4)
for degrees in range(0, 360, 60):  # arched openings
    away, side = turn(degrees + 82), np.cross(UP, turn(degrees + 82))
    curve = [(0.034 * np.cos(a), 1.06 + 0.05 * np.sin(a)) for a in np.linspace(0, np.pi, 8)]
    for name, material, grow, inner, outer in (("tower_arch", "pale", 1.45, 0.09, 0.150),
                                               ("tower_opening", "dark", 1.0, 0.09, 0.157)):
        outline = [(0.034 * grow, 0.84), *[(x * grow, 1.06 + (y - 1.06) * grow) for x, y in curve], (-0.034 * grow, 0.84)]
        model.loft(name, material, *([tower + away * (r - 0.02 * (y - 0.84) / 0.25) + side * x + UP * y for x, y in outline]
                                     for r in (inner, outer)))
for degrees in (20, 165, 285):  # leaning props round the tower
    pillar("tower_prop", "rose", tower + turn(degrees) * 0.24 + UP * 0.55, tower + turn(degrees) * 0.14 + UP * 1.10,
           (0.035, 0.05), (0.02, 0.025), degrees + 90)
fin = [[(-0.125, 1.55, 0.05), (0.05, 1.55, 0.06), (0.05, 1.55, -0.06), (-0.125, 1.55, -0.05)],
       [(-0.105, 1.74, 0.03), (-0.010, 1.72, 0.035), (-0.010, 1.72, -0.035), (-0.105, 1.74, -0.03)],
       [(-0.108, 1.985, 0.012), (-0.012, 1.92, 0.018), (-0.012, 1.92, -0.018), (-0.108, 1.985, -0.012)]]
fin = [tower + np.array(level) for level in fin]
model.loft("tower_fin", "rose", fin[0], fin[1])
model.loft("tower_fin", "clay", fin[1], fin[2])

# --- spires, back left -------------------------------------------------------------------
pillar("spire", "pale", above(368, 350, -0.60), above(346, 285, -0.60), (0.045, 0.04), (0.036, 0.034))
pillar("spire", "pale", above(346, 290, -0.60), above(344, 155, -0.60), (0.036, 0.034), (0.030, 0.028))
pillar("spire_tip", "clay", above(344, 158, -0.60), above(347, 130, -0.60), (0.035, 0.032), (0.028, 0.026))
pillar("spire_block", "pale", above(392, 355, -0.59), above(392, 262, -0.59), (0.05, 0.045), (0.046, 0.042))
pillar("spire_block", "clay", above(392, 264, -0.59), above(393, 240, -0.59), (0.05, 0.046), (0.04, 0.036))
a = np.linspace(0, 2 * np.pi, 12, endpoint=False)
model.tube("spire_ring", "rose", above(378, 291, -0.538) + 0.018 * np.stack([np.cos(a), np.sin(a), 0 * a], 1),
           0.007, 6, closed=True)
pillar("spire_thorn", "clay", above(444, 350, -0.64), above(436, 207, -0.64), (0.032, 0.03), (0.010, 0.010))
pillar("spire_foot", "clay", above(436, 395, -0.63), above(436, 305, -0.63), (0.05, 0.05), (0.04, 0.04))
pillar("spire_foot", "rose", above(385, 420, -0.60), above(385, 345, -0.60), (0.09, 0.07), (0.065, 0.05))
pillar("tower_step", "rose", above(495, 400, -0.66), above(497, 310, -0.66), (0.05, 0.07), (0.045, 0.055))

# --- front feet and step -----------------------------------------------------------------
feet = ((
    [(-0.34, 0, 0.60), (-0.35, 0, 0.68), (-0.11, 0, 0.745), (-0.06, 0, 0.62), (-0.10, 0, 0.45), (-0.33, 0, 0.42)], 0.14), (
    [(0.04, 0, 0.60), (0.06, 0, 0.745), (0.27, 0, 0.74), (0.37, 0, 0.63), (0.33, 0, 0.50), (0.08, 0, 0.45)], 0.15))
for outline, height in feet:
    outline = axis + np.array(outline)
    stone("foot", "pale", outline, outline.mean(0) + (outline - outline.mean(0)) * 0.9 + UP * height, 0.03)
pillar("step", "rose", axis + [-0.01, 0, 0.60], axis + [-0.01, 0.08, 0.59], (0.09, 0.06), (0.08, 0.05))

# --- invented back: a walled-up door and buttresses --------------------------------------
for degrees in (-155, -128, -40, -18):
    r = reach(np.radians(degrees), 0)
    pillar("back_buttress", "rose", axis + turn(degrees) * (r + 0.01), axis + turn(degrees) * (r - 0.07) + UP * 0.62,
           (0.05, 0.07), (0.04, 0.04), degrees + 90)
pillar("back_door", "dark", tower + [0, 0.04, -0.23], tower + [0, 0.42, -0.215], (0.07, 0.04), (0.06, 0.03))
pillar("back_lintel", "pale", tower + [0, 0.41, -0.22], tower + [0, 0.48, -0.21], (0.10, 0.05), (0.09, 0.04))

model.save(HERE / "hosp1b0.glb")
