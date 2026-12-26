#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Defence tower level 3 (defencetower2b0), modelled by hand from its HD sprite.

A white drum under a dark armoured lid with a team-coloured ring, two side turrets, a
taller block behind and a gate with a round gun port in front. `at(x, y, height)` takes a
pixel of the 256 px HD sprite enlarged to 1024 px, and a height in map tiles. The back is
invented: the sprite does not show it. README.md beside this file has the steps.

    python content-src/gfx/authored/buildings/defencetower2b0.py    # rewrites defencetower2b0.glb
"""
import sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[3] / "tools/artwork"))
from building_mesh import Model, SpriteView, ring_faces, spline, unit  # noqa: E402

at = SpriteView(1024, tiles=2)
model = Model("defence_tower_level_3", {
    "white": ((226, 226, 226), 0.6),
    "armour": ((72, 70, 72), 0.6),
    "armour_light": ((112, 110, 112), 0.6),
    "armour_dark": ((44, 42, 46), 0.7),
    "black": ((14, 14, 16), 0.8),
    "line": ((142, 148, 178), 0.5),
    "glyph": ((198, 200, 204), 0.5),
    "team": ((60, 205, 85), 0.3),
})
TILE = 512  # pixels a tile
UP = np.array([0.0, 1, 0])


class Drum:
    """An upright oval solid: `profile` lists (half width in pixels, height) from the foot up,
    `squash` is its depth over its width."""

    def __init__(self, foot, profile, squash, sides=96):
        self.foot, self.squash, self.sides = np.asarray(foot), squash, sides
        self.radii, self.heights = np.array(profile, float).T

    def point(self, degrees, height, out=0.0):
        """On the wall; 0 degrees is right, 90 faces the viewer."""
        a, r = np.radians(degrees), np.interp(height, self.heights, self.radii) / TILE + out
        return self.foot + [r * np.cos(a), height, r * np.sin(a) * self.squash]

    def part(self, name, material, profile):
        """A band of the surface, listed from the foot up and in to the middle."""
        a = np.linspace(0, 2 * np.pi, self.sides, endpoint=False)
        rings = [self.foot + np.stack([np.cos(a) * r / TILE, 0 * a + h, np.sin(a) * r / TILE * self.squash], 1) for r,
                 h in profile]
        model.add(name, material, np.concatenate(rings), ring_faces(len(profile), self.sides))

    def seen(self, x, y):
        """The surface under a pixel, from the top down."""
        for height in np.arange(self.heights[-1], 0, -0.003):
            point = at(x, y, height)
            across, _, deep = (point - self.foot) * TILE
            if np.hypot(across, deep / self.squash) <= np.interp(height, self.heights, self.radii):
                return point
        return at(x, y)

    def patch(self, name, material, start, end, low, high, out=0.012, steps=14):
        """A plate on the wall between two bearings and two heights."""
        angles, heights = np.linspace(start, end, steps), np.linspace(low, high, 5)
        for a, b in zip(angles[:-1], angles[1:]):
            for h, k in zip(heights[:-1], heights[1:]):
                corners = ((a, h), (b, h), (b, k), (a, k))
                model.loft(name, material, [self.point(*c, -0.02) for c in corners], [self.point(*c, out) for c in corners])


def wire(name, material, points, width, sides=6, closed=False, **how):
    model.tube(name, material, spline(points, 6, closed=closed), width / TILE, sides, closed=closed, **how)


def glyph(centre, size, up=UP):
    """A small pale block with a mark on it."""
    up = unit(np.asarray(up, float))
    right = unit(np.cross(up, [0, 0, 1.0]))
    front = np.cross(right, up)
    lower, upper = ([centre + right * u * size * k + front * v * size * k + up * h for u,
                     v in ((1, 1), (1, -1), (-1, -1), (-1, 1))]
                    for k, h in ((1, -0.01), (0.8, size * 0.8)))
    model.loft("glyph", "glyph", lower, upper)
    turn = np.linspace(0.6, 5.6, 14)
    mark = [centre + (right * np.cos(t) + front * np.sin(t)) * size * 0.42 + up * size * 0.82 for t in turn]
    model.tube("glyph_mark", "armour_light", mark, size * 0.10, 5)


# --- main drum ------------------------------------------------------------------------------
# The lid is drawn centred at y 404 and the foot at about y 689, which is 1.1 tiles of height.
LID = 1.10
LIP = 0.91  # the lid's lower edge
drum = Drum(at(533, 689), [(270, 0), (276, 0.06), (281, 0.4), (286, 0.75), (288, LIP), (300, 0.94), (302, 1.0),
                           (296, 1.06), (280, LID), (262, 1.112), (250, 1.1), (205, 1.11), (100, 1.145), (0, 1.155)], 0.8,
                           128)
drum.part("drum_foot", "armour_dark", [(282, 0), (284, 0.05), (274, 0.075)])
drum.part("drum", "white", [(274, 0.05), (281, 0.4), (286, 0.75), (286, LIP)])
drum.part("lid", "armour", [(284, LIP), (297, 0.925), (303, 0.96), (302, 1.01), (296, 1.06), (281, LID)])
drum.part("lid_ring", "armour_light", [(281, LID), (268, 1.115), (254, 1.108)])
drum.part("lid_groove", "black", [(254, 1.108), (250, 1.07), (242, 1.07)])
drum.part("team_ring", "team", [(243, 1.06), (243, 1.105), (238, 1.115), (227, 1.115), (222, 1.105), (222, 1.075)])
drum.part("lid_plate", "armour", [(222, 1.075), (216, 1.10), (205, 1.11), (100, 1.145), (0, 1.155)])
turn = np.arange(0, 360, 5)
model.tube("lid_line", "line", [drum.point(a, 0.925, 0.012) for a in turn], 0.006, 6, closed=True)
model.tube("lid_line", "line", [drum.foot + [np.cos(t) * 0.55, 1.098, np.sin(t) * 0.55 * 0.8] for t in np.radians(turn)],
           0.006, 6, closed=True)
hub = (510, 398)  # the shutter's blades meet here
for blade in (((455, 288), (460, 345), (475, 378), hub), (hub, (545, 350), (600, 323), (665, 313), (702, 324)),
              (hub, (580, 388), (640, 400), (697, 443)), (hub, (545, 430), (549, 475), (520, 545)),
              (hub, (480, 445), (420, 465), (365, 460), (330, 435))):
    wire("shutter", "line", [drum.seen(*p) for p in blade], 4)
glyph(drum.seen(447, 400), 0.048)
for start, end, low, high in ((72, 108, 0.67, 0.87), (137, 172, 0.40, 0.66), (205, 235, 0.55, 0.78), (305, 335, 0.55, 0.78)):
    drum.patch("window_frame", "armour_light", start - 2.5, end + 2.5, low - 0.025, high + 0.025, 0.008)
    drum.patch("window", "black", start, end, low, high, 0.016)
for a in (28, 128, 180, 196, 244, 270, 296, 344):  # seams between the wall's plates
    model.tube("seam", "armour_light", [drum.point(a, h, 0.002) for h in np.linspace(0.06, LIP, 8)], 0.007, 5)

# --- side turrets ------------------------------------------------------------------------------


def neck(turret, half, height, inset):
    """A low passage joining a turret to the drum."""
    start, end = turret.foot, drum.foot + (turret.foot - drum.foot) * inset
    side = unit(np.cross(end - start, UP)) * half
    model.loft("neck", "armour", [start + side, end + side, end - side, start - side],
               [p + UP * height for p in (start + side * 0.9, end + side * 0.9, end - side * 0.9, start - side * 0.9)])


left = Drum(at(168, 536), [(88, 0), (92, 0.05), (92, 0.62), (112, 0.65), (122, 0.69), (118, 0.745), (95, 0.775),
                           (0, 0.80)], 0.75, 64)
left.part("turret", "armour", [(96, 0), (96, 0.04), (90, 0.06), (92, 0.62)])
left.part("turret_cap", "armour_dark", [(92, 0.62), (112, 0.65), (122, 0.69), (118, 0.745)])
left.part("turret_top", "armour", [(118, 0.745), (95, 0.775), (0, 0.80)])
model.tube("turret_line", "line", [left.foot + [np.cos(t) * 0.216, 0.755,
                                                np.sin(t) * 0.216 * 0.75] for t in np.radians(turn)],
           0.006, 6, closed=True)
left.patch("turret_stripe", "white", 74, 101, 0.02, 0.61, 0.008, 6)
left.patch("turret_slit", "black", 82, 192, 0.27, 0.45, 0.016)
left.patch("turret_slit", "black", 212, 262, 0.27, 0.45, 0.016)
glyph(left.seen(142, 345), 0.040)
neck(left, 0.08, 0.62, 0.5)

right = Drum(at(850, 624), [(98, 0), (99, 0.05), (97, 0.50), (93, 0.58), (74, 0.71), (44, 0.775), (0, 0.79)], 0.8, 64)
right.part("turret", "armour", [(102, 0), (102, 0.04), (97, 0.06), (97, 0.50), (93, 0.58)])
right.part("turret_top", "armour", [(93, 0.58), (74, 0.71), (44, 0.775), (0, 0.79)])
model.tube("turret_line", "line", [right.point(a, 0.545, 0.001) for a in turn], 0.006, 6, closed=True)
stripe = np.array([right.seen(x, y) for x, y in ((853, 575), (860, 555), (874, 520), (890, 480), (906, 440))])
model.tube("turret_stripe", "white", spline(stripe, 5, closed=False), 0.030, 8, flatten=UP * 0.4 + [0, 0, 1])
right.patch("turret_stripe", "white", 77, 95, 0.02, 0.50, 0.010, 5)
right.patch("turret_slit", "black", -28, 122, 0.17, 0.35, 0.026)
right.patch("turret_slit", "black", 285, 318, 0.17, 0.35, 0.016)
neck(right, 0.17, 0.52, 0.5)

# --- tall block behind ----------------------------------------------------------------------------
tall = Drum(at(601, 388), [(240, 0), (243, 0.05), (243, 0.5), (241, 0.82), (230, 0.89), (200, 0.93), (0, 0.95)], 0.50)
hump = Drum(tall.foot, [(174, 0.4), (174, 0.88), (166, 0.96), (142, 1.02), (90, 1.07), (0, 1.09)], 0.67)
tall.part("block_foot", "armour_dark", [(250, 0), (250, 0.05), (242, 0.07)])
tall.part("block", "armour", [(242, 0.05), (243, 0.5), (241, 0.82), (230, 0.89), (200, 0.93), (0, 0.95)])
hump.part("block_hump", "armour", list(zip(hump.radii, hump.heights)))
model.tube("block_line", "line", [hump.point(a, 0.965, 0.002) for a in turn], 0.006, 6, closed=True)
model.ellipsoid("block_lamp", "glyph", hump.seen(537, 128) + [0, 0.012, 0], (0.055, 0.05, 0.055), 12)
for reach in ((500, 158), (535, 162), (494, 132)):  # the lamp's little feet
    model.tube("block_lamp", "glyph", np.linspace(hump.seen(530, 135), hump.seen(*reach), 5),
               [0.018, 0.014, 0.01, 0.008, 0.002], 6)
vent = hump.seen(690, 138)
model.lathe("vent", "armour_light", vent, [(0.064, -0.03), (0.066, 0.012), (0.058, 0.018), (0.052, 0.010), (0.05, -0.03)],
            32)
model.lathe("vent_hole", "black", vent, [(0.053, -0.03), (0.053, 0.008), (0, 0.008)], 32)
for start, end in ((200, 232), (248, 292), (308, 340)):  # invented windows and stripes on the back
    tall.patch("window_frame", "armour_light", start - 2, end + 2, 0.525, 0.755, 0.008)
    tall.patch("window", "black", start, end, 0.55, 0.73, 0.016)
for a in (240, 300):
    tall.patch("block_stripe", "white", a - 4, a + 4, 0.07, 0.81, 0.008, 4)

# --- gate with its gun port ---------------------------------------------------------------------------
GATE = 0.55  # height; its face leans back
corners = [at(350, 953), at(728, 953), at(692, 738, GATE), at(396, 738, GATE)]
away = unit(np.cross(corners[1] - corners[0], corners[3] - corners[0]))


def on_gate(x, y, out=0.0):
    """The gate's face under a pixel."""
    start, ray = at(x, y), np.array([0, at.sin, at.cos])
    return start + ray * ((corners[0] - start) @ away / (ray @ away)) + away * out


def gate_plate(name, material, outline, out, low=-0.02):
    model.loft(name, material, [on_gate(*p, low) for p in outline], [on_gate(*p, out) for p in outline])


deep = np.array([0, 0, -0.42])
model.loft("gate", "white", [corners[0], corners[1], corners[1] + deep, corners[0] + deep],
           [corners[3], corners[2], corners[2] + deep * 0.6, corners[3] + deep * 0.6])
for a, b in ((0, 3), (1, 2)):
    model.tube("gate_edge", "armour", np.linspace(corners[a] + [0, 0.02, 0], corners[b], 4), 0.022, 8)
PLATE = [(440, 850), (446, 815), (475, 785), (520, 768), (600, 768), (645, 788), (672, 820), (678, 858),
                                    (668, 900), (640, 928), (600, 943), (510, 943), (468, 922), (446, 890)]
gate_plate("port_plate", "armour", spline(PLATE, 5), 0.03)
for tab in (((398, 826), (450, 826), (450, 850), (398, 850)), ((398, 874), (455, 874), (455, 898), (398, 898)),
            ((670, 846), (720, 846), (720, 866), (670, 866))):
    gate_plate("port_tab", "armour_dark", tab, 0.022)
port = on_gate(556, 854, 0.03)
east, north = np.array([1.0, 0, 0]), np.cross(away, [1.0, 0, 0])


def port_ring(radius, out, count=40):
    return [port + (east * np.cos(t) + north * np.sin(t)) * radius + away * out
            for t in np.linspace(0, 2 * np.pi, count, endpoint=False)]


model.tube("port_ring", "armour_light", port_ring(0.152, 0), 0.020, 8, closed=True)
model.tube("port_ring", "armour", port_ring(0.118, 0.012), 0.032, 10, closed=True)
model.tube("port_line", "line", port_ring(0.094, 0.034), 0.006, 6, closed=True)
model.loft("port_hole", "black", port_ring(0.10, -0.02), port_ring(0.10, 0.012))
for x, y in ((540, 858), (556, 842), (570, 856), (554, 876)):
    model.ellipsoid("port_glint", "glyph", on_gate(x, y, 0.043), 0.007, 4)
# The bar resting along the top of the gate
bar = [drum.seen(x, y) + [0, 0, 0.03] for x, y in ((388, 716), (420, 738), (480, 752), (545, 756), (610, 750), (670, 732),
                                                   (706, 710))]
wire("gate_bar", "armour", bar, 25, 12)
for end in (bar[0], bar[-1]):
    model.ellipsoid("gate_bar", "armour_light", end, 0.056, 12)

model.save(HERE / "defencetower2b0.glb")
