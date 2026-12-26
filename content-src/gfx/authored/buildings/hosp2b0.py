#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Hospital level 3 (hosp2b0), modelled by hand from its HD sprite.

`at(x, y, height)` takes a pixel of the HD sprite enlarged to 1024 px wide, and a height
in map tiles. Most parts hang on the tank, so two more helpers give points on it:
`above(x, y, z)` the height at which a pixel lies `z` tiles in front of the tank's axis,
`wall(x, y, out)` the point of the tank's wall behind a pixel. The back is invented.

    python content-src/gfx/authored/buildings/hosp2b0.py    # rewrites hosp2b0.glb
"""
import sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[3] / "tools/artwork"))
from building_mesh import Model, SpriteView, ring_faces, spline, unit  # noqa: E402

at = SpriteView(1024, tiles=2)
model = Model("hospital_level_3", {"steel": ((132, 132, 134), 0.45), "steel_dark": ((78, 78, 82), 0.6),
                                   "black": ((34, 34, 38), 0.8), "white": ((228, 228, 230), 0.35),
                                   "gold": ((190, 134, 42), 0.4), "gold_dark": ((140, 94, 28), 0.5),
                                   "team": ((28, 165, 52), 0.25), })
UP, EAST, SOUTH = np.eye(3)[1], np.eye(3)[0], np.eye(3)[2]

RIM = 1.40         # height of the rim pipe's centre
RIM_RADIUS = 0.64  # from the tank's axis to the rim pipe's centre
RIM_PIPE = 0.10    # thickness of the rim pipe (radius)
FOOT_PIPE = 0.088  # the same for the white pipe round the foot
POOL = 1.31        # height of the liquid
SIDES = 96         # points around the tank
axis = at(482, 495, RIM) * [1, 0, 1]


def turn(degrees):
    """Unit direction from the axis: 0 is right, 90 toward the viewer."""
    a = np.radians(degrees)
    return np.array([np.cos(a), 0, np.sin(a)])


def above(x, y, z):
    """The point behind a pixel that lies z tiles in front of the tank's axis."""
    low = at(x, y, 0)
    return low + (axis[2] + z - low[2]) / (at(x, y, 1) - low)[2] * (at(x, y, 1) - low)


def girth(height):
    """The tank at a height: centre, radius and squareness. The foot is a little squarer than the rim."""
    t = 1 - np.clip(height / RIM, 0, 1)
    return axis + EAST * 0.035 * t, 0.665 + 0.02 * t, 2 + 0.6 * t


def around(height, extra=0.0, count=SIDES):
    """Ring of points around the tank, `extra` outside its wall."""
    middle, radius, power = girth(height)
    a = np.linspace(0, 2 * np.pi, count, endpoint=False)
    c, s = np.cos(a), np.sin(a)
    reach = radius / (np.abs(c)**power + np.abs(s)**power)**(1 / power) + extra
    return middle + np.stack([reach * c, 0 * a + height, reach * s], 1)


def wall(x, y, out=0.0):
    """The point `out` tiles in front of the wall behind a pixel."""
    height = 0.7
    for _ in range(40):
        middle, radius, power = girth(height)
        side = min(abs(at(x, y)[0] - middle[0]) / (radius + out), 0.995)
        point = above(x, y, (radius + out) * (1 - side**power)**(1 / power))
        height = (height + point[1]) / 2
    return point


def rings(name, material, *loops):
    """A closed skin through rings of equal size, from the bottom up."""
    model.solid(name, material, np.concatenate(loops), ring_faces(len(loops), len(loops[0])))


def box(name, material, middle, half, axes=(EAST, UP, SOUTH), power=5, detail=12):
    """A box with rounded edges; a higher power is squarer."""
    a = np.linspace(0, 2 * np.pi, 4 * detail, endpoint=False)
    points = np.concatenate([np.stack([np.sin(t) * np.cos(a), 0 * a + np.cos(t), np.sin(t) * np.sin(a)], 1)
                             for t in np.linspace(0, np.pi, 2 * detail + 1)])
    points /= (np.abs(points)**power).sum(1, keepdims=True)**(1 / power)
    model.solid(name, material, middle + (points * half) @ np.array(axes), ring_faces(2 * detail + 1, 4 * detail))


def collar(name, material, point, direction, radius, length):
    """A thick band round a pipe that passes `point` along `direction`."""
    steps = np.array([-1, -0.92, -0.6, 0, 0.6, 0.92, 1])
    model.tube(name, material, point + np.outer(steps * length / 2, unit(np.asarray(direction, float))),
               radius * np.array([0.80, 0.94, 1, 1.02, 1, 0.94, 0.80]), 28)


def plate(name, material, pixels, thick, hole=None, base=-0.02):
    """A raised plate on the wall, traced clockwise or not; `hole` is an outline with as many points."""
    if hole is None:
        pixels = spline(pixels, 3)
    n = len(pixels)
    bottom, top = (np.array([wall(x, y, d) for x, y in pixels]) for d in (base, thick * 0.65))
    middle = np.mean(pixels, 0)
    toward = np.tile(middle, (n, 1)) if hole is None else np.array(hole)
    loops = [bottom, top]
    for t, d in ((0.12, 0.92), (0.3, 1.0)):
        loops.append(np.array([wall(x, y, thick * d) for x, y in pixels * (1 - t) + toward * t]))
    if hole is None:
        loops.append(np.tile(wall(*middle, thick * 1.05), (n, 1)))
    else:
        loops += [np.array([wall(x, y, d) for x, y in hole]) for d in (thick * 0.85, 0.0)]
    rings(name, material, *loops)


# --- tank: wall, rim, foot, liquid -------------------------------------------------------
rings("wall", "steel", around(0.0, 0.0), around(0.10), around(0.30, 0.006), around(0.32, -0.006),
      around(0.335, -0.006), around(0.355, 0.004), around(0.8), around(1.2), around(1.27, 0.002), around(RIM, -0.01),
      around(RIM + 0.04, -0.04), around(RIM, -0.09), around(POOL - 0.2, -0.09))
model.tube("foot_pipe", "white", around(FOOT_PIPE, -0.055), FOOT_PIPE, 20, closed=True)
model.lathe("rim", "steel", axis + UP * RIM,
            [(RIM_RADIUS + RIM_PIPE * np.cos(a), RIM_PIPE * np.sin(a)) for a in np.linspace(0, 2 * np.pi, 21)], SIDES)
model.lathe("rim_seam", "steel_dark", axis + UP * (RIM - 0.105),
            [(0.60, 0), (0.70, 0), (0.70, 0.03), (0.60, 0.03), (0.60, 0)], SIDES)
model.lathe("liquid", "team", axis + UP * POOL, [(0, -0.05), (0.58, -0.05), (0.58, 0), (0.3, 0.004), (0, 0.006)], SIDES)

# --- clamps round the rim ----------------------------------------------------------------
for degrees, width, thick in ((117, 0.085, 0.118), (59, 0.10, 0.118), (178, 0.13, 0.125), (4, 0.06, 0.12),
                              (-122, 0.10, 0.12), (-51, 0.08, 0.118)):
    a = np.radians(degrees) + np.linspace(-0.5, 0.5, 9) * width / RIM_RADIUS
    path = axis + UP * RIM + RIM_RADIUS * np.stack([np.cos(a), 0 * a, np.sin(a)], 1)
    model.tube("rim_clamp", "white", path, thick * np.array([0.82, 0.95, 1, 1, 1, 1, 1, 0.95, 0.82]), 24)
for degrees in (-112, -68, -62):  # welds at the back
    a = np.radians(degrees) + np.linspace(-0.012, 0.012, 3)
    model.tube("rim_weld", "steel_dark", axis + UP * RIM + RIM_RADIUS * np.stack([np.cos(a), 0 * a, np.sin(a)], 1),
               RIM_PIPE * 1.03, 24)
# The clamp on the left ends in a claw that grips the wall.
claw = [axis + UP * h + turn(172) * d for h, d in ((RIM + 0.05, 0.73), (RIM - 0.06, 0.74), (RIM - 0.2, 0.69),
                                                   (RIM - 0.33, 0.665))]
model.tube("rim_claw", "white", spline(claw, 6, closed=False), np.linspace(0.055, 0.012, 19), 12)

# --- gold scope on its post, back --------------------------------------------------------
scope = above(458, 95, -0.70)
lean = np.radians(42)  # the scope looks up at the viewer
front = SOUTH * np.cos(lean) + UP * np.sin(lean)
frame = (EAST, np.cross(front, EAST), front)
model.tube("scope_post", "steel", spline([axis + [-0.05, RIM - 0.05, -0.62], scope - UP * 0.24, scope - UP * 0.1], 6,
                                         closed=False), 0.078, 20)
collar("scope_collar", "steel_dark", scope - UP * 0.25, UP, 0.088, 0.05)
box("scope", "gold", scope, (0.112, 0.130, 0.080), frame, 5)
box("scope_back", "gold_dark", scope - front * 0.06, (0.118, 0.118, 0.07), frame, 5)
box("scope_glass", "team", scope + front * 0.070 + frame[1] * 0.05, (0.058, 0.040, 0.022), frame, 3, 8)
box("scope_button", "white", scope + front * 0.074 - frame[1] * 0.075, (0.028, 0.012, 0.012), frame, 3, 5)

# --- funnel and its hose, back -----------------------------------------------------------
funnel = above(583, 195, -0.68)
model.lathe("funnel", "white", funnel, [(0, -0.16), (0.045, -0.16), (0.045, -0.02), (0.035, 0.02), (0.035, 0.05),
                                        (0.082, 0.10), (0.086, 0.125), (0.074, 0.135), (0.062, 0.115), (0.03, 0.075),
                                        (0, 0.07)], 32)
hose = [funnel + [0.03, 0.02, 0], above(630, 187, -0.70), above(665, 190, -0.69), above(688, 225, -0.63),
        above(690, 262, -0.60)]
model.tube("funnel_hose", "black", spline(hose, 8, closed=False), 0.024, 10)

# --- vent stack, back left ---------------------------------------------------------------
stack = above(122, 325, -0.36)
elbow = [axis + UP * (RIM - 0.02) + turn(208) * 0.62, stack + [0.085, -0.01, 0.03], stack + [0.012, 0.03, 0],
         stack + UP * 0.12]
model.tube("stack_elbow", "steel", spline(elbow, 8, closed=False), 0.066, 20)
collar("stack_socket", "steel", elbow[1] + [0.02, 0, 0.0], elbow[1] - elbow[0], 0.105, 0.10)
model.lathe("stack", "white", stack, [(0, 0.0), (0.066, 0.0), (0.07, 0.03), (0.07, 0.12), (0.06, 0.14), (0.06, 0.2),
                                      (0.078, 0.22), (0.08, 0.42), (0.07, 0.44), (0.07, 0.46), (0.08, 0.48),
                                      (0.076, 0.56), (0.06, 0.575), (0.055, 0.55), (0, 0.55)], 32)
model.lathe("stack_band", "steel_dark", stack, [(0.05, 0.142), (0.074, 0.145), (0.074, 0.205), (0.05, 0.21),
                                                (0.05, 0.142)], 32)
model.lathe("stack_band", "steel_dark", stack, [(0.06, 0.435), (0.077, 0.437), (0.077, 0.468), (0.06, 0.47),
                                                (0.06, 0.435)], 32)

# --- gold feed pipe over the rim, right --------------------------------------------------
PIPE = 0.074
drop = axis + EAST * 0.825  # the pipe runs down the wall here
inlet = axis + [0.505, 0, -0.10]
over = [inlet + UP * (POOL - 0.04), inlet + UP * (RIM + 0.06), inlet + [0.02, RIM + 0.25, -0.04],
        axis + [0.62, RIM + 0.36, -0.10], drop + [-0.06, RIM + 0.33, -0.06], drop + UP * (RIM + 0.16), drop + UP * RIM]
model.tube("feed_pipe", "gold", spline(over, 10, closed=False), PIPE + 0.012, 24)
model.tube("feed_pipe", "gold", [drop + UP * h for h in (RIM, 1.0, 0.66)], PIPE, 24)
collar("feed_collar", "white", inlet + UP * (RIM + 0.13), [0.05, 1, 0], 0.095, 0.09)
box("feed_block", "steel", axis + [0.67, RIM + 0.045, 0.0], (0.09, 0.115, 0.13), power=6)
box("feed_joint", "white", drop + [0.0, RIM + 0.03, 0], (0.088, 0.13, 0.10), power=6)
box("feed_joint_side", "steel", drop + [0.075, RIM + 0.05, -0.02], (0.048, 0.14, 0.085), power=7)
collar("feed_collar", "white", drop + UP * (RIM + 0.165), UP, 0.096, 0.045)
collar("feed_collar", "white", drop + UP * 0.69, UP, 0.096, 0.05)
box("feed_valve", "white", drop + UP * 0.48, (0.084, 0.185, 0.085), power=4)
box("feed_valve_side", "steel", drop + [0.06, 0.53, -0.03], (0.052, 0.15, 0.07), power=7)
model.tube("feed_valve_knob", "gold", [drop + [0, 0.50, 0.06], drop + [0, 0.505, 0.105]], 0.044, 20)
a = np.linspace(0, 2 * np.pi, 24, endpoint=False)
model.tube("feed_valve_ring", "steel_dark",
           drop + [0, 0.50, 0.082] + 0.050 * np.stack([np.cos(a), np.sin(a), 0 * a], 1), 0.010, 8, closed=True)
model.tube("feed_tail", "steel", [drop + UP * 0.34, drop + [-0.02, 0.22, 0], drop + [-0.13, 0.13, 0]], 0.062, 16)
for degrees in (14, -12):  # braces against the wall, wider at the foot
    away, side = turn(degrees), np.cross(UP, turn(degrees))
    sections = []
    for h, d, w in ((0.14, 0.09, 0.075), (0.62, 0.0, 0.03)):
        corners = ((0.62, 1), (0.70 + d, 0.8), (0.70 + d, -0.8), (0.62, -1))
        sections.append([axis + away * r + UP * h + side * w * s for r, s in corners])
    model.loft("brace", "white", *sections)

# --- clamp over the foot pipe, front right -----------------------------------------------
foot = around(FOOT_PIPE, -0.055)
ring = np.roll(foot, -6, 0)
model.tube("foot_clamp", "steel", ring[:9],
           FOOT_PIPE * np.array([1.05, 1.2, 1.22, 1.22, 1.22, 1.22, 1.22, 1.2, 1.05]), 20)
model.tube("foot_clamp_band", "white", ring[7:11], FOOT_PIPE * np.array([1.1, 1.32, 1.32, 1.1]), 20)
box("foot_clamp_lug", "steel", foot[9] + [0.03, 0.10, 0.0], (0.075, 0.16, 0.075), power=5)

# --- gold return pipe, left --------------------------------------------------------------
bend = [above(190, 715, -0.12), above(138, 722, -0.10), above(108, 765, 0.0), above(106, 825, 0.16),
        above(133, 878, 0.34), above(185, 910, 0.53), above(235, 910, 0.57), wall(290, 893, -0.06)]
bend = spline(bend, 10, closed=False)
girths = np.interp(np.linspace(0, 1, len(bend)), [0, 0.4, 0.6, 0.9, 1], [0.08, 0.08, 0.105, 0.105, 0.09])
model.tube("return_pipe", "gold", bend, girths, 24)
for place, radius, length in ((0.41, 0.10, 0.07), (0.49, 0.108, 0.045), (0.93, 0.13, 0.055), (0.13, 0.10, 0.05)):
    i = int(place * (len(bend) - 1))
    collar("return_collar", "white", bend[i], bend[i + 1] - bend[i - 1], radius, length)

# --- big gold badge with the light, front ------------------------------------------------
LIGHT = (502, 966)  # its middle
turns = np.radians(np.arange(0, 360, 15))
oval = [(LIGHT[0] + 99 * np.cos(a), LIGHT[1] + 36 * np.sin(a)) for a in turns]
hexagon = [(640, 966), (632, 995), (612, 1018), (588, 1040), (555, 1051), (525, 1053), (500, 1053), (475, 1053),
           (448, 1047), (418, 1034), (392, 1012), (372, 988), (360, 966), (360, 935), (366, 910), (386, 893),
           (425, 882), (465, 876), (502, 875), (540, 877), (575, 884), (602, 894), (612, 915), (632, 940)]
plate("badge", "gold", np.array(hexagon), 0.055, oval)
plate("badge_light", "team", oval, 0.028)
plate("badge_finger", "gold", [(322, 915), (332, 893), (350, 889), (366, 900), (362, 950), (362, 995), (345, 1000),
                               (326, 990)], 0.075)
plate("badge_finger", "gold", [(606, 890), (622, 885), (637, 893), (638, 920), (636, 948), (608, 940)], 0.085)
plate("badge_finger", "gold", [(588, 1005), (618, 978), (652, 945), (672, 946), (685, 965), (672, 985), (630, 1012),
                               (592, 1038)], 0.085)
plate("badge_finger", "gold", [(398, 1012), (430, 1004), (460, 1016), (458, 1036), (432, 1048), (412, 1036)], 0.08)
plate("badge_plate", "gold_dark", [(402, 892), (440, 884), (474, 882), (470, 920), (440, 926), (408, 938)], 0.062)

# --- small badge, right ------------------------------------------------------------------
rim = [(764 + 41 * np.cos(a) + 6 * np.sin(a) * -1, 848 + 60 * np.sin(a)) for a in turns]
glass = [(767 + 20 * np.cos(a) - 5 * np.sin(a), 849 + 41 * np.sin(a)) for a in turns]
plate("small_badge", "gold", np.array(rim), 0.05, glass)
plate("small_badge_glass", "team", glass, 0.024)
plate("small_badge_tail", "gold", [(698, 900), (712, 884), (735, 872), (745, 895), (722, 903), (704, 908)], 0.04)

# --- invented back: a hatch, two ribs and a drain ----------------------------------------
for degrees in (-125, -90, -55):
    path = [axis + turn(degrees) * r + UP * h for h, r in ((0.12, 0.71), (0.4, 0.70), (0.9, 0.69), (1.30, 0.69))]
    model.tube("back_rib", "white" if degrees == -90 else "steel_dark", spline(path, 6, closed=False), 0.035, 12)
hatch = axis + turn(-108) * 0.70 + UP * 0.62
model.tube("back_hatch", "gold", [hatch - turn(-108) * 0.06, hatch + turn(-108) * 0.02], 0.13, 32)
model.tube("back_hatch_glass", "team", [hatch, hatch + turn(-108) * 0.03], 0.085, 32)
drain = [axis + turn(-72) * r + UP * h for r, h in ((0.62, 0.55), (0.76, 0.52), (0.79, 0.40), (0.77, 0.12),
                                                    (0.77, 0.0))]
model.tube("back_drain", "steel", spline(drain, 8, closed=False), 0.05, 16)

model.save(HERE / "hosp2b0.glb")
