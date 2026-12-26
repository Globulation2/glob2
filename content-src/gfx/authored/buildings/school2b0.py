#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""School level 3 (school2b0), modelled by hand from its HD sprite.

`at(x, y, height)` takes a pixel of the 256 px HD sprite enlarged to 1024 px, and a
height in map tiles, so a part moves by pointing at a new place in the art. The back
is invented: the sprite does not show it. README.md beside this file has the steps.

    python content-src/gfx/authored/buildings/school2b0.py    # rewrites school2b0.glb
"""
import sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[3] / "tools/artwork"))
from building_mesh import Model, SpriteView, ring_faces, spline, unit  # noqa: E402

at = SpriteView(1024, tiles=2)
model = Model("school_level_3", {
    "stone_light": ((205, 205, 205), 0.8),
    "stone_mid": ((160, 160, 160), 0.85),
    "stone_dark": ((88, 88, 88), 0.9),
    "stone_black": ((42, 42, 44), 0.95),
    "white": ((240, 240, 240), 0.5),
    "team": ((60, 205, 85), 0.3),
    "crystal_blue": ((112, 142, 205), 0.3),
    "red": ((208, 34, 34), 0.4),
    "shell": ((186, 146, 122), 0.55),
})
UP = np.array([0.0, 1, 0])

# --- four-armed body -------------------------------------------------------------------
ROOF = 0.42     # height of the roof's edge
CHANNEL = 0.383  # height of the dark X sunk into the roof
SAMPLES = 320   # points around the body
OUTER = [  # the roof's edge, clockwise from the back left arm
    (150, 340), (200, 300), (270, 290), (345, 308), (410, 355), (510, 380), (615, 355), (700, 318), (780, 296),
    (848, 320), (850, 375), (800, 430), (735, 490), (715, 540), (745, 600), (800, 660), (845, 720), (830, 775),
    (745, 800), (660, 760), (590, 712), (500, 688), (420, 696), (340, 738), (280, 790), (200, 832), (130, 832),
    (105, 780), (150, 710), (220, 640), (265, 580), (265, 520), (225, 460), (165, 400)]
INNER = [  # the edge of the dark X
    (315, 372), (350, 378), (420, 425), (505, 440), (600, 420), (690, 378), (728, 380), (735, 398), (695, 455),
    (668, 525), (672, 575), (705, 625), (715, 655), (680, 664), (620, 640), (520, 618), (430, 626), (350, 668),
    (305, 672), (290, 645), (322, 590), (333, 545), (322, 470), (305, 410)]
centre = at(497, 545, ROOF)


def resample(curve, count):
    """Evenly spaced points on a closed curve."""
    loop = np.vstack([curve, curve[:1]])
    walked = np.r_[0, np.cumsum(np.linalg.norm(np.diff(loop, axis=0), axis=1))]
    where = np.linspace(0, walked[-1], count, endpoint=False)
    return np.stack([np.interp(where, walked, loop[:, k]) for k in range(3)], 1)


def bearing(points):
    return np.arctan2(points[:, 2] - centre[2], points[:, 0] - centre[0])


edge = resample(spline([at(x, y, ROOF) for x, y in OUTER]), SAMPLES)
inner = spline([at(x, y, ROOF) for x, y in INNER])
order = np.argsort(bearing(inner))
reach = np.interp(bearing(edge), bearing(inner)[order], np.hypot(*(inner - centre)[order][:, [0, 2]].T), period=2 * np.pi)
channel = centre + reach[:, None] * np.stack([np.cos(bearing(edge)), 0 * reach, np.sin(bearing(edge))], 1)
along = unit(np.roll(edge, -1, 0) - np.roll(edge, 1, 0))
outward = np.cross(along, UP)
if ((edge - centre) * outward).sum() < 0:
    outward = -outward
for _ in range(6):
    outward = unit(outward + np.roll(outward, 1, 0) + np.roll(outward, -1, 0))


def level(points, height):
    return np.column_stack([points[:, 0], np.full(len(points), height), points[:, 2]])


def out(distance, height):
    """The body's outline moved outward, at a height."""
    return level(edge + outward * distance, height)


def roof(t, height):
    """Between the roof's edge (t = 0) and the edge of the dark X (t = 1)."""
    return level(edge * (1 - t) + channel * t, height)


def floor(t):
    """Between the centre (t = 0) and the edge of the dark X (t = 1)."""
    return level(centre + (channel - centre) * t, CHANNEL)


def band(name, material, *rings):
    """Rings from the outside in (or the ground up), facing out."""
    vertices, faces = np.concatenate(rings), np.array(ring_faces(len(rings), SAMPLES))
    a, b, c = np.moveaxis(vertices[faces], 1, 0)
    normal = np.cross(b - a, c - a)
    if normal[:, 1].sum() + ((a - centre) * normal)[:, [0, 2]].sum() < 0:
        faces = faces[:, ::-1]
    model.add(name, material, vertices, faces)


band("body_foot", "stone_mid", out(0.055, 0), out(0.05, 0.05), out(0.025, 0.075), out(-0.03, 0.085))
band("body_wall", "stone_dark", out(-0.03, 0.085), out(-0.045, 0.2), out(-0.03, 0.33))
band("body_rim", "stone_light", out(-0.03, 0.33), out(0.012, 0.35), out(0.016, 0.385), out(0, 0.415),
     out(-0.02, 0.428), roof(0.38, 0.43))
band("body_terrace", "stone_mid", roof(0.38, 0.43), roof(0.44, 0.407), roof(0.60, 0.407))
band("body_inner_rim", "stone_light", roof(0.60, 0.407), roof(0.64, 0.42), roof(0.93, 0.42), roof(1, 0.41))
band("body_channel", "stone_dark", roof(1, 0.41), floor(0.97), floor(0.4), floor(0))

# --- wall: buttresses, claws, arched recesses and the door ---------------------------------
BAYS = 26
door = int(np.argmin(np.linalg.norm(edge - at(497, 690, ROOF), axis=1)))


def wall(sample):
    """Ground point, outward and sideways directions at a point around the body."""
    i = int(sample) % SAMPLES
    return edge[i] * [1, 0, 1], outward[i], along[i]


def buttress(sample, material, width=0.022):
    ground, away, side = wall(sample)
    sections = []
    for height, back, front, half in ((0, -0.05, 0.085, width * 1.5), (0.17, -0.06, 0.03, width),
                                      (0.36, -0.05, 0.022, width * 0.8)):
        sections.append([ground + UP * height + side * s + away * d for s, d in
                         ((half, back), (half * 0.6, front), (-half * 0.6, front), (-half, back))])
    model.loft("buttress", material, sections[0], sections[1])
    model.loft("buttress", material, sections[1], sections[2])


def arch(name, material, sample, width, height, distance=-0.026, sill=0.085):
    ground, away, side = wall(sample)
    curve = [(width * np.cos(a), height + width * np.sin(a)) for a in np.linspace(0, np.pi, 9)]
    outline = [(width, 0), *curve, (-width, 0)]
    back, front = ([ground + side * x + away * d + UP * (sill + y) for x, y in outline]
                   for d in (distance - 0.04, distance))
    model.loft(name, material, back, front)


for bay in range(BAYS):
    between = door + (bay + 0.5) * SAMPLES / BAYS
    buttress(between, "stone_light" if bay % 3 == 0 else "stone_mid")
    if bay:
        arch("arch", "stone_black", door + bay * SAMPLES / BAYS, 0.034, 0.13)
    if bay % 2 == 0:
        ground, away, _ = wall(between)
        claw = [ground + away * d + UP * h for d, h in ((0, 0.39), (0.03, 0.39), (0.045, 0.34), (0.04, 0.30))]
        model.tube("claw", "white", claw, [0.016, 0.014, 0.008, 0.001], 8)
arch("door_frame", "stone_light", door, 0.06, 0.15, 0, 0)
arch("door", "stone_black", door, 0.042, 0.14, 0.008, 0)

# --- studded slots on the arms --------------------------------------------------------------
for start, end in (((322, 632), (392, 598)), ((622, 594), (680, 636)), ((322, 404), (362, 436)), ((702, 396), (652, 440))):
    start, end = at(*start, 0.385), at(*end, 0.385)
    model.tube("slot", "stone_light", np.linspace(start, end, 9), 0.022, flatten=UP)
    for t in np.linspace(0.15, 0.85, 6):
        model.ellipsoid("slot_stud", "stone_mid", start + (end - start) * t + [0, 0.01, 0], (0.008, 0.006, 0.012), 4)

# --- domed hall -----------------------------------------------------------------------------
DOME = 0.29  # radius
hall = at(503, 373, 0.47)
dome = hall + [0, 0.01, 0]
model.lathe("collar", "stone_light", hall + [0, 0, 0.03],
            [(0, -0.1), (0.375, -0.1), (0.37, -0.055), (0.335, -0.03), (0.315, 0.005), (0.30, 0.02), (0, 0.02)], 64)
model.lathe("dome", "team", dome, [(DOME * np.cos(t), DOME * np.sin(t)) for t in np.linspace(0, np.pi / 2, 20)], 64)
# Struts: a ring round the small top panel, which leans to the viewer, and five ribs down.
pole = unit(np.array([0.02, np.cos(np.radians(18)), np.sin(np.radians(18))]))
east = unit(np.array([1.0, 0, 0]) - pole * pole[0])
south = np.cross(pole, east)


def on_dome(polar, turn):
    return np.sin(polar) * (np.cos(turn) * east + np.sin(turn) * south) + np.cos(polar) * pole


ring = np.array([on_dome(0.42 + 0.03 * np.cos(3 * a), a) for a in np.linspace(0, 2 * np.pi, 48, endpoint=False)])
model.tube("dome_strut", "stone_dark", dome + ring * DOME * 1.005, 0.026, flatten=ring, closed=True)
for turn in np.radians([20, 98, 158, 232, 306]):
    rib = np.array([on_dome(t, turn + 0.14 * np.sin(3 * (t - 0.42))) for t in np.linspace(0.42, 2, 40)])
    rib = rib[rib[:, 1] > -0.02]
    model.tube("dome_strut", "stone_dark", dome + rib * DOME * 1.005, np.linspace(0.022, 0.032, len(rib)), flatten=rib)
turn = np.linspace(0, 2 * np.pi, 64, endpoint=False)
model.tube("dome_base_ring", "stone_dark",
           dome + np.stack([np.cos(turn) * DOME, 0 * turn + 0.005, np.sin(turn) * DOME], 1), 0.02, 8, closed=True)
nub = hall + [-0.075, -0.05, 0.345]
model.tube("collar_nub", "stone_mid", nub + [[0, 0.045, -0.05], [0, 0.03, 0], [0, -0.03, 0.04]], [0.012, 0.036, 0.01])
spike = at(345, 512, 0.40)
model.tube("collar_spike", "white", spike + [[0.05, 0.03, -0.03], [0, 0, 0], [-0.03, 0.03, 0.05]], [0.02, 0.017, 0.001], 8)
model.ellipsoid("white_ball", "white", at(553, 594, 0.41), 0.026, 10)

# --- blue lattice ball on its stalk behind the dome --------------------------------------------
BALL = 0.125  # radius
ball = at(521, 160, 0.80)
stalk = [hall + [0, 0.05, -0.30], hall + [0.02, 0.18, -0.31], ball + [0, -0.08, 0.02], ball]
model.tube("ball_stalk", "stone_dark", spline(stalk, 8, closed=False), 0.03, 12)
model.ellipsoid("ball", "crystal_blue", ball, BALL * 0.97, 20)
# A football: every icosahedron edge cut in thirds, nearest neighbours joined.
golden = (1 + 5**0.5) / 2
ico = np.array([p for x in (-1, 1) for y in (-golden, golden) for p in ((0, x, y), (x, y, 0), (y, 0, x))])
corners = unit(np.array([(2 * a + b) / 3 for a in ico for b in ico if abs(np.linalg.norm(a - b) - 2) < 0.01]))
gaps = np.linalg.norm(corners[:, None] - corners[None], axis=2)
for i, j in np.argwhere(np.triu(gaps < gaps[gaps > 0.01].min() * 1.05, 1)):
    model.tube("ball_lattice", "stone_light", ball + unit(np.linspace(corners[i], corners[j], 5)) * BALL, 0.0095, 6)

# --- team-colour lamps, one on each arm -----------------------------------------------------------
for i, (x, y) in enumerate(((277, 360), (770, 357), (263, 670), (718, 670))):
    lamp = at(x, y, 0.425)
    model.lathe("lamp_ring", "stone_mid", lamp, [(0.075, -0.03), (0.105, -0.03), (0.108, 0.004), (0.094, 0.018),
                                                 (0.08, 0.008), (0.075, -0.01)], 32)
    model.lathe("lamp", "team", lamp, [(0.082 * np.cos(t), 0.045 * np.sin(t) - 0.005)
                                       for t in np.linspace(0, np.pi / 2, 8)], 32)
    a = np.linspace(0, 4.2, 16) + 0.5 + i * 1.3
    model.tube("lamp_glyph", "stone_light", lamp + np.stack([0.045 * np.cos(a), 0 * a + 0.033, 0.045 * np.sin(a)], 1),
               np.linspace(0.009, 0.004, 16), 6)

# --- red slabs in their claw bracket, left ------------------------------------------------------------
slabs = at(140, 612, 0.13)
for x, z, height, half, lean in ((-0.047, 0.02, 0.40, 0.066, -0.13), (0, -0.02, 0.46, 0.066, -0.09),
                                 (0.047, -0.06, 0.51, 0.062, -0.05)):
    rise = unit(unit(np.array([-0.05, 0.86, -0.5])) + [lean, 0, 0])
    side = unit(np.array([1, 0, 0.55]))
    thick = unit(np.cross(side, rise))
    foot = slabs + [x, 0, z]
    sections = []
    for middle, width, depth, slant in ((foot, half * 0.55, 0.03, 0), (foot + rise * height * 0.55 + thick * 0.012, half, 0.034, 0),
                                        (foot + rise * height, half * 0.95, 0.026, -0.035)):
        sections.append([middle + side * s * width + thick * d * depth + rise * s * slant
                         for s, d in ((1, 1), (1, -1), (-1, -1), (-1, 1))])
    model.loft("red_slab", "red", sections[0], sections[1])
    model.loft("red_slab", "red", sections[1], sections[2])
for path in (((235, 520, 0.2), (190, 590, 0.16), (150, 640, 0.10), (75, 665, 0.05), (30, 640, 0.07), (60, 585, 0.17), (105, 550, 0.24)),
             ((225, 600, 0.12), (190, 630, 0.09), (130, 650, 0.08)),
             ((210, 480, 0.28), (215, 530, 0.24), (190, 570, 0.2))):
    path = spline([at(*p) for p in path], 8, closed=False)
    model.tube("bracket", "stone_mid", path, np.linspace(0.036, 0.016, len(path)), 7, smooth=False)
model.ellipsoid("bracket_foot", "stone_mid", at(60, 668, 0.03), (0.055, 0.04, 0.045), 5, smooth=False)

# --- brown spiral shell in white cups, right ------------------------------------------------------------
shell = at(908, 520, 0.30)
face = unit(np.array([0.12, 0.75, 0.62]))  # the way the spiral faces
right = np.array([1, 0, -0.15])
right = unit(right - face * (right @ face))
t = np.linspace(0, 1, 110)
a = -(1 - t) * 2 * np.pi * 1.75 - 0.45
spiral = np.cos(a)[:, None] * right + np.sin(a)[:, None] * np.cross(face, right)
model.tube("shell", "shell", shell + (0.02 + 0.128 * t**1.15)[:, None] * spiral + face * (0.055 * (1 - t))[:, None],
           (0.024 + 0.080 * t**1.1) * (1 + 0.035 * np.cos(t * 70)), 18)
model.ellipsoid("shell_core", "shell", shell - face * 0.02, (0.11, 0.06, 0.11), 14)
model.ellipsoid("shell_cup", "white", at(885, 642, 0.07), (0.085, 0.05, 0.055), 12)
model.ellipsoid("shell_cup", "white", at(752, 541, 0.20), (0.055, 0.045, 0.04), 12)
model.ellipsoid("shell_socket", "stone_mid", at(785, 575, 0.14), (0.04, 0.06, 0.04), 12)
arm = ((740, 560, 0.18), (800, 600, 0.12), (860, 650, 0.05), (940, 650, 0.05), (960, 610, 0.1))
model.tube("shell_arm", "stone_mid", spline([at(*p) for p in arm], 8, closed=False), 0.026, 8)

# --- boulders by the door ----------------------------------------------------------------------------------
model.boulder("boulder", "stone_mid", at(462, 890), (0.13, 0.13, 0.11), seed=4)
model.boulder("boulder", "stone_mid", at(607, 880), (0.095, 0.10, 0.085), seed=7)
model.boulder("boulder", "stone_mid", at(570, 942), (0.105, 0.075, 0.075), seed=12)

model.save(HERE / "school2b0.glb")
