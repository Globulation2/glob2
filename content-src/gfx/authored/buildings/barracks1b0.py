#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Barracks level 2 (barracks1b0), modelled by hand from its HD sprite.

`at(x, y, height)` takes a pixel of the 512 x 552 px HD sprite enlarged to 1536 px
wide, and a height in map tiles, so a part moves by pointing at a new place in the art.
The back is invented: the sprite does not show it. README.md beside this file has the steps.

A drum stands in a round pit with a wall of bone about its edge; three arms bridge the gap
to the drum and the team-coloured blade is planted in the pit. The grass is y = 0; the pit and
the drum were traced standing on it and `sunk` moves them down their line of sight.

    python content-src/gfx/authored/buildings/barracks1b0.py    # rewrites barracks1b0.glb
"""
import numpy as np

from barracks0b0 import HERE, UP, Model, Wall, at, ink, ring_faces, stack, unit
from building_mesh import spline

model = Model("barracks_level_2", {
    "bone": ((236, 226, 214), 0.6),
    "bone_mid": ((198, 190, 184), 0.7),
    "bone_grey": ((150, 145, 146), 0.8),
    "crevice": ((88, 80, 80), 0.95),
    "vein": ((200, 66, 38), 0.6),
    "plate": ((136, 128, 119), 0.9),
    "soil": ((136, 88, 42), 1.0),
    "soil_low": ((112, 72, 34), 1.0),
    "soil_dark": ((92, 58, 30), 1.0),
    "team": ((60, 205, 85), 0.2),
    "team_line": ((28, 120, 48), 0.3),
})
SINK = 1.12  # how far down the pit's floor lies
PIT = 0.05   # floor between the ring and the drum, before it is sunk
RING = 0.34  # height of the ring wall at the back; it is lower in front
DECK = 1.48  # floor of the drum's top
RIM = 1.55   # height of the rim round it
SOUTH = np.array([0.0, 0, 1])
DOWN = at(0, 0) - at(0, 0, 1)  # one tile lower, at the same sprite pixel


def sunk(first, share=None):
    """Move the parts made since `first` = len-per-part snapshot `made()` down the line of sight, all the
    way or by share(columns, rows) of it."""
    for key, pieces in model.parts.items():
        for i in range(first.get(key, 0), len(pieces)):
            triangles, normals = pieces[i]
            part = 1.0
            if share is not None:
                part = share((triangles[..., 0] / 4 + 0.5) * 1536,
                             (triangles[..., 2] * at.sin - triangles[..., 1] * at.cos) * 384 + 768)[..., None]
            pieces[i] = triangles + DOWN * SINK * part, normals


def made():
    return {key: len(pieces) for key, pieces in model.parts.items()}


def curve(points, steps=8):
    return spline([at(*p) for p in points], steps, closed=False)


def bar(name, material, points, radius, sides=10, flatten=None, steps=8):
    """A tube through (column, row, height) points, its radius given at each of them."""
    path = curve(points, steps)
    where = np.linspace(0, 1, len(path))
    model.tube(name, material, path, np.interp(where, np.linspace(0, 1, len(radius)), radius), sides, flatten)
    return path


def hoop(name, material, path, profile, scale=None, share=1.0):
    """A closed wall along a level path; `profile` lists (distance outward, height), scaled round
    the path by `scale` and the heights also by `share`."""
    scale = np.ones(len(path)) if scale is None else scale
    along = unit(np.roll(path, -1, 0) - np.roll(path, 1, 0))
    outward = np.cross(along, UP)
    if ((path - path.mean(0)) * outward).sum() < 0:
        outward = -outward
    rings = [path + outward * (d * scale)[:, None] + UP * (h * scale * share)[:, None] for d, h in profile]
    model.solid(name, material, np.concatenate(rings), ring_faces(len(rings), len(path), wrap=True))


def ribbed(name, centre, radii, axis, count, seed=0):
    """A bulb of bone wrapped in ribs across `axis`."""
    model.ellipsoid(name, "bone_mid", centre, np.array(radii) * 0.94, 12)
    axis = unit(np.asarray(axis, float))
    side = unit(np.cross(axis, UP))
    top = np.cross(side, axis)
    turn = np.linspace(0, 2 * np.pi, 28, endpoint=False)
    for i, t in enumerate(np.linspace(-0.78, 0.78, count)):
        loop = axis * t + np.sqrt(1 - t * t) * (np.cos(turn)[:, None] * side + np.sin(turn)[:, None] * top)
        model.tube(name, "bone" if i % 2 == seed % 2 else "bone_grey", centre + loop * radii * 0.97,
                   0.75 * max(radii) / count, 7, flatten=loop, closed=True)


# --- pit ---------------------------------------------------------------------------------
RING_LINE = [  # the crown of the ring wall, clockwise from the gate at the front
    (735, 1526), (560, 1492), (400, 1428), (285, 1365), (205, 1300), (150, 1210), (132, 1080), (124, 910), (150, 770),
    (195, 668), (265, 598), (365, 512), (455, 443), (540, 400), (640, 368), (750, 354), (870, 351), (1000, 358), (1100, 388),
    (1185, 432), (1265, 497), (1335, 584), (1388, 690), (1420, 810), (1424, 930), (1407, 1050), (1368, 1140),
    (1305, 1240), (1230, 1330), (1150, 1390), (1040, 1438), (900, 1492)]


def ring_height(y):
    """The ring's height by the sprite row of its crown."""
    return np.interp(y, [900, 1350], [RING, 0.21])


ring = spline([at(x, y, ring_height(y)) * [1, 0, 1] for x, y in RING_LINE], 10)
low = np.repeat([ring_height(y) / RING for _, y in RING_LINE], 10)  # each point's share of the full height
low = np.mean([np.roll(low, k) for k in range(-6, 7)], 0)
heart = ring.mean(0)
SAMPLES = len(ring)
wall = model.pit("pit", ring[::2], SINK - PIT, 0.74, [("soil", 0.5), ("soil_low", 0.8), ("soil_dark", 1.0)], "soil_dark")
rng = np.random.default_rng(5)
for i in range(150):  # clods in the wall
    size = rng.uniform(0.06, 0.15)
    share = rng.uniform(0.05, 0.9)
    model.boulder("clod", "soil" if share < 0.5 else "soil_low" if share < 0.8 else "soil_dark", wall(rng.uniform(), share),
                  (size, size * 0.8, size * 0.6), seed=100 + i)

# --- ring wall -----------------------------------------------------------------------------
JOINTS = 26
phase = (np.arange(SAMPLES) * JOINTS / SAMPLES) % 1
swell = 1 - 0.13 * np.exp(-((np.minimum(phase, 1 - phase) / 0.07) ** 2))  # a groove at every joint
hoop("ring_wall", "bone_grey", ring, [(0.135, 0), (0.13, 0.10), (-0.10, 0.10), (-0.10, 0)], share=low)
hoop("ring_wall", "bone_mid", ring, [(0.115, 0.05), (0.13, 0.15), (0.10, 0.25), (-0.085, 0.25), (-0.10, 0.14),
                                     (-0.09, 0.05)], swell, low)
hoop("ring_crown", "bone", ring, [(0.105, 0.20), (0.095, 0.29), (0.04, RING), (-0.04, RING), (-0.08, 0.29),
                                  (-0.09, 0.20)], swell, low)
for i in range(0, SAMPLES, 23):  # veins across the crown
    i, j = i % SAMPLES, (i + 7) % SAMPLES
    side = unit(ring[i] - heart)
    model.tube("ring_vein", "vein", [ring[i] + side * 0.125 + UP * 0.12 * low[i], ring[i] + side * 0.10 + UP * 0.27 * low[i],
                                     (ring[i] + ring[j]) / 2 + UP * (RING - 0.002) * low[i],
                                     ring[j] - side * 0.085 + UP * 0.27 * low[i]],
               [0.007, 0.013, 0.011, 0.006], 6)

# --- gate block at the front -------------------------------------------------------------------
gate = at(738, 1598)
for half, low, high, front, material in ((0.12, 0, 0.25, 0.015, "bone_mid"), (0.065, 0, 0.29, 0.035, "bone")):
    foot = [gate + [x, low, z] for x, z in ((-half, front), (half, front), (half, -0.25), (-half, -0.25))]
    head = [p + [-0.2 * (p[0] - gate[0]), high, -0.02 if p[2] > gate[2] else 0.02] for p in foot]
    model.loft("gate_block", material, foot, head)

# --- drum --------------------------------------------------------------------------------------
drum_parts = made()
drum = Wall([(PIT, 482, 1080, 980, 1455), (0.4, 465, 1092, 955, 1462), (0.9, 430, 1125, 915, 1468),
             (1.25, 398, 1158, 885, 1470),
             (RIM - 0.09, 380, 1176, 872, 1474)], power=2.25)
drum.core(model, "drum_core", "crevice")
PANELS = [  # how far it stands out, material, outline
    (0.05, "bone_mid", [(405, 1112), (440, 1092), (470, 1165), (520, 1225), (548, 1330), (590, 1440), (505, 1428),
                        (472, 1320),
                        (442, 1215)]),
    (0.05, "bone", [(555, 1250), (600, 1228), (690, 1252), (712, 1272), (640, 1360), (590, 1400), (565, 1330)]),
    (0.06, "bone_mid", [(600, 1198), (762, 1202), (762, 1240), (602, 1246), (580, 1222)]),
    (0.06, "bone", [(808, 1196), (955, 1172), (975, 1198), (885, 1232), (808, 1242)]),
    (0.05, "bone_grey", [(478, 1125), (592, 1192), (572, 1215), (528, 1202), (482, 1160)]),
    (0.10, "bone", [(768, 1190), (800, 1190), (800, 1242), (768, 1242)]),
    (0.09, "bone_mid", [(722, 1254), (808, 1254), (808, 1284), (722, 1284)]),
    (0.06, "bone_grey", [(722, 1289), (808, 1289), (808, 1307), (722, 1307)]),
    (0.09, "bone", [(725, 1312), (808, 1312), (800, 1342), (770, 1354), (735, 1342)]),
    (0.05, "bone_mid", [(818, 1250), (960, 1212), (985, 1240), (970, 1300), (930, 1392), (900, 1365), (850, 1300)]),
    (0.04, "bone_grey", [(995, 1190), (1068, 1202), (1062, 1260), (1040, 1390), (985, 1400), (980, 1290), (992, 1245)]),
    (0.05, "plate", [(702, 1366), (815, 1366), (820, 1450), (706, 1450)]),
    (0.04, "bone_mid", [(648, 1372), (694, 1368), (696, 1448), (655, 1440), (622, 1405)]),
    (0.04, "bone_mid", [(828, 1322), (850, 1315), (895, 1376), (930, 1430), (850, 1440), (830, 1380)]),
    (0.07, "bone_grey", [(712, 1290), (718, 1345), (660, 1362), (690, 1310)])]
for thick, material, outline in PANELS:
    drum.stone(model, "drum_panel", material, outline, thick)
turn = np.linspace(0, 2 * np.pi, 18, endpoint=False)
for x, y, r in ((908, 1287, 34), (611, 1290, 27)):  # portholes
    for size, thick, material in ((1.25, 0.075, "crevice"), (1.0, 0.09, "bone")):
        drum.stone(model, "drum_porthole", material, np.stack([x + r * size * np.cos(turn), y + r * size * np.sin(turn)],
                                                              1), thick)
drum.courses(model, "drum_panel", ("bone", "bone_mid", "bone_grey", "bone_mid"), [0.06, 0.55, 1.0, 1.42],
             np.radians(-202), np.radians(22), 0.36, 0.045, seed=9)
for line in ([(480, 1360), (580, 1312), (640, 1268), (690, 1250)],
             [(490, 1425), (620, 1408), (800, 1376), (950, 1305), (980, 1262)],
             [(1068, 1245), (990, 1280), (950, 1305)], [(830, 1450), (850, 1360)], [(595, 1190), (600, 1240), (625, 1275)],
             [(960, 1190), (988, 1240), (965, 1305), (985, 1355), (1035, 1398)], [(612, 1455), (700, 1448)],
             [(740, 1470), (840, 1440)]):
    path = drum.seen([tuple(p) for a, b in zip(line, line[1:]) for p in np.linspace(a, b, 5)], 0.095)
    model.tube("drum_vein", "vein", path, np.linspace(0.016, 0.008, len(path)), 6)

RIM_EDGE = [(778, 568), (900, 575), (1010, 610), (1085, 660), (1140, 725), (1176, 805), (1184, 880), (1162, 960),
            (1140, 1010),
            (1105, 1075), (1040, 1130), (960, 1168), (850, 1190), (740, 1195), (620, 1180), (540, 1140), (470, 1080),
            (420, 1030),
            (385, 975), (370, 900), (378, 820), (412, 750), (465, 690), (540, 638), (650, 592)]
edge = spline([at(x, y, RIM) for x, y in RIM_EDGE], 6) * [1, 0, 1]
centre = edge.mean(0)
model.solid("deck", "plate", np.vstack([centre + (edge - centre) * 0.97 + UP * (DECK - 0.1),
                                        centre + (edge - centre) * 0.97 + UP * DECK,
                                        np.tile(centre + UP * DECK, (len(edge), 1))]), ring_faces(3, len(edge)),
                                        smooth=False)
phase = (np.arange(len(edge)) * 22 / len(edge)) % 1
swell = 1 - 0.02 * (np.minimum(phase, 1 - phase) < 0.08)
hoop("rim", "bone_mid", edge, [(0.0, 1.30), (0.035, 1.36), (0.03, 1.45), (-0.115, 1.45), (-0.12, 1.36), (-0.115, 1.30)],
     swell)
hoop("rim", "bone", edge, [(0.02, 1.42), (0.012, 1.485), (-0.02, RIM), (-0.07, RIM), (-0.10, 1.475), (-0.105, 1.42)], swell)
for x, y, w in ((805, 578, 0.055), (655, 605, 0.045), (415, 790, 0.045), (1165, 850, 0.04), (780, 1190, 0.05)):  # clamps
    model.ellipsoid("rim_clamp", "bone", at(x, y, RIM - 0.02), (w, 0.05, w), 4, smooth=False)
for x, y, w in ((1050, 1105, 0.11), (1025, 1150, 0.08), (432, 1100, 0.08), (570, 1172, 0.06)):
    model.ellipsoid("rim_clamp", "bone_mid", at(x, y, RIM - 0.05), (w, 0.11, w), 6, smooth=False)
for line in ([(400, 1000), (540, 960), (600, 900), (740, 845)], [(740, 845), (650, 810), (580, 805), (600, 850), (600, 900)],
             [(560, 850), (520, 850)], [(450, 1055), (640, 1020), (760, 992), (900, 950), (985, 885), (1115, 845)],
             [(1115, 845), (1020, 812), (960, 805), (980, 850), (985, 885)],
             [(610, 1070), (740, 1090), (860, 1050), (1010, 1015), (1130, 990)],
             [(605, 660), (620, 700), (640, 780)], [(610, 692), (680, 680), (740, 705), (740, 775)],
             [(700, 700), (830, 672), (980, 645)],
             [(845, 610), (825, 680)], [(770, 775), (820, 830), (850, 885)], [(845, 985), (820, 1055)],
             [(580, 920), (590, 965), (635, 1000)],
             [(965, 920), (975, 965), (1020, 1000)], [(610, 1070), (630, 1150)], [(990, 660), (1020, 780)],
             [(1000, 1070), (1075, 1062)],
             [(860, 1050), (870, 1090), (830, 1150)], [(740, 1090), (745, 1140), (790, 1180)], [(1000, 690), (1060, 680)]):
    ink(model, "deck_vein", "vein", line, DECK, 0.017)
sunk(drum_parts)

# --- upper left knob, its post and its arm to the drum -------------------------------------------
knob_parts = made()
KNOB = 0.72
foot = at(528, 440, RING) * [1, 0, 1]
model.lathe("knob_post", "bone_mid", foot, [(0, 0), (0.22, 0), (0.20, 0.2), (0.16, 0.40), (0.16, 0.55), (0, 0.62)], 14)
model.ellipsoid("knob", "bone", at(505, 395, KNOB), (0.19, 0.11, 0.13), 14)
model.ellipsoid("knob", "bone", at(580, 380, KNOB), (0.13, 0.11, 0.12), 14)
model.ellipsoid("knob", "bone_mid", at(540, 420, KNOB - 0.05), (0.22, 0.13, 0.16), 6, smooth=False)
model.ellipsoid("knob", "bone_mid", at(447, 398, KNOB - 0.1), (0.075, 0.08, 0.08), 8)
bar("arm", "bone_mid", [(535, 430, 0.66), (540, 500, 0.95), (540, 570, 1.2), (560, 635, 1.44)], [0.15, 0.10, 0.09, 0.12], 8)
for dx, material in ((-22, "bone"), (20, "bone")):
    bar("arm_rib", material, [(535 + dx, 460, 0.86), (538 + dx, 520, 1.10), (540 + dx, 580, 1.32),
                              (565 + dx * 1.6, 630, 1.52)],
        [0.03, 0.028, 0.028, 0.035], 6)
bar("arm_vein", "vein", [(502, 585, 1.32), (530, 570, 1.36), (565, 548, 1.32)], [0.014, 0.014, 0.01], 6)
bar("knob_vein", "vein", [(425, 392, 0.72), (480, 425, 0.80), (560, 420, 0.84), (610, 415, 0.75), (632, 380, 0.7)],
    [0.012] * 5, 6)
sunk(knob_parts, lambda x, y: np.clip((y - 440) / 190, 0, 1))

# --- leaf-shaped arm, back right --------------------------------------------------------------------
leaf_parts = made()
bar("leaf", "bone_mid", [(1042, 425, 0.52), (1048, 480, 0.80), (1045, 540, 1.08), (1040, 595, 1.32), (1040, 640, 1.48)],
    [0.02, 0.085, 0.125, 0.095, 0.10], 6)
bar("leaf_edge", "bone", [(1012, 452, 0.60), (1030, 432, 0.62), (1048, 445, 0.70), (1072, 500, 0.98), (1068, 560, 1.22),
                          (1062, 620, 1.48)],
    [0.006, 0.018, 0.02, 0.026, 0.024, 0.03], 6)
bar("leaf_edge", "bone", [(988, 522, 1.02), (1015, 505, 1.0), (1018, 560, 1.24), (1020, 625, 1.50)],
    [0.004, 0.022, 0.03, 0.03], 6)
bar("leaf_vein", "vein", [(990, 520, 1.04), (1030, 495, 1.05), (1066, 480, 0.95)], [0.008, 0.012, 0.01], 6)
bar("leaf_brace", "bone_grey", [(1042, 425, 0.52), (1042, 400, 0.30)], [0.03, 0.06], 6)
sunk(leaf_parts, lambda x, y: np.clip((y - 425) / 205, 0, 1))

# --- left arm: a spiked elbow between the ring and the drum --------------------------------------------
arm_parts = made()
bar("arm", "bone_mid", [(170, 1090, 0.30), (250, 1100, 0.62), (320, 1080, 0.98), (400, 1040, 1.34)],
    [0.10, 0.12, 0.12, 0.10], 8)
model.ellipsoid("elbow", "bone", at(300, 1090, 0.88), (0.14, 0.11, 0.12), 6, smooth=False)
model.loft("elbow_plate", "bone", [at(*p) for p in ((318, 1000, 1.2), (372, 992, 1.38), (395, 1062, 1.32),
                                                    (335, 1062, 1.08))],
           [at(*p) for p in ((322, 996, 1.27), (370, 990, 1.44), (390, 1050, 1.39), (338, 1050, 1.15))])
bar("spike", "bone", [(338, 1010, 1.2), (322, 970, 1.32), (313, 930, 1.42)], [0.06, 0.03, 0.002], 6)
bar("spike", "bone_grey", [(350, 1090, 0.95), (358, 1125, 0.75), (333, 1175, 0.45)], [0.05, 0.03, 0.002], 6)
bar("spike", "bone_grey", [(205, 1040, 0.4), (240, 985, 0.5), (272, 955, 0.62)], [0.012, 0.045, 0.03], 5, flatten=UP)
bar("spike", "bone_grey", [(200, 1045, 0.4), (260, 1062, 0.6), (300, 1050, 0.8)], [0.02, 0.025, 0.01], 5)
bar("arm_vein", "vein", [(262, 1070, 0.98), (315, 1065, 1.12), (370, 1088, 1.28), (440, 1062, 1.50)],
    [0.012, 0.016, 0.016, 0.014], 6)
bar("arm_vein", "vein", [(318, 1000, 1.30), (375, 998, 1.44), (440, 982, 1.52)], [0.008, 0.014, 0.014], 6)
sunk(arm_parts, lambda x, y: np.clip((x - 190) / 210, 0, 1))

# --- machinery along the left of the ring ------------------------------------------------------------------
for low, high, scale in ((0.0, 0.34, 1.0), (0.34, 0.52, 0.8)):  # upper left block with its window
    corners = [at(x, y, 0.5) for x, y in ((250, 562), (300, 600), (290, 740), (262, 790), (128, 755), (108, 690),
                                          (150, 625))]
    middle = np.mean(corners, 0)
    base = [middle + (p - middle) * (1.0 if low == 0 else 0.98) for p in corners]
    tip = [middle + (p - middle) * (0.98 if low == 0 else scale) for p in corners]
    model.loft("left_block", "bone_mid" if low == 0 else "bone", [p * [1, 0, 1] + UP * low for p in base],
               [p * [1, 0, 1] + UP * high for p in tip])
model.ellipsoid("left_block", "bone", at(152, 690, 0.33), (0.115, 0.15, 0.15), 12)
WINDOW = [(172, 690), (222, 690), (228, 718), (210, 752), (160, 763), (140, 748)]
for grow, height, material in ((1.18, 0.535, "bone_grey"), (0.95, 0.555, "bone")):
    middle = np.mean(WINDOW, 0)
    outline = [middle + (np.array(p) - middle) * grow for p in WINDOW]
    face = np.array([at(x, y, height) for x, y in outline])
    stack(model, "left_window", material, [face - UP * 0.1, face], outline)
# hoops over the ring
for y, half, height in ((800, 0.15, 0.42), (842, 0.14, 0.45), (900, 0.17, 0.44), (985, 0.15, 0.40), (1040, 0.145, 0.40)):
    middle = at(150 if y < 1000 else 146, y, height) * [1, 0, 1]
    arch = np.linspace(0, np.pi, 15)
    model.tube("left_hoop", "bone" if half > 0.145 else "bone_grey",
               middle + np.stack([half * np.cos(arch), height * np.sin(arch), 0.06 * np.cos(arch)], 1), 0.055, 7,
               flatten=SOUTH)
bar("left_vein", "vein", [(85, 975, 0.30), (150, 938, 0.50), (205, 915, 0.45), (218, 880, 0.3)],
    [0.01, 0.016, 0.016, 0.02], 6)
bar("left_vein", "vein", [(85, 1052, 0.28), (150, 1028, 0.44), (205, 1025, 0.32)], [0.01, 0.014, 0.01], 6)
bar("left_vein", "vein", [(115, 665, 0.42), (190, 638, 0.56), (300, 630, 0.36)], [0.008, 0.013, 0.01], 6)
ribbed("left_ribs", at(228, 1165, 0.30), (0.21, 0.24, 0.20), (1, 0.1, 0.1), 5)
ribbed("left_bulb", at(165, 1300, 0.24), (0.28, 0.25, 0.25), (0.85, 0.1, -0.5), 7, seed=1)
bar("left_vein", "vein", [(85, 1355, 0.22), (140, 1330, 0.44), (200, 1295, 0.50), (258, 1262, 0.36)],
    [0.008, 0.014, 0.016, 0.01], 6)
bar("left_vein", "vein", [(185, 1195, 0.5), (215, 1215, 0.52), (215, 1262, 0.52), (195, 1300, 0.5)],
    [0.02, 0.026, 0.018, 0.012], 6)

# --- crest over the back of the ring: skull, trunk, teeth and spines ------------------------------------------
for x, y, h, radii, material in ((700, 350, 0.40, (0.19, 0.14, 0.13), "bone_mid"),
                                 (800, 345, 0.46, (0.12, 0.16, 0.13), "bone"),
                                 (870, 345, 0.45, (0.17, 0.17, 0.13), "bone_mid"),
                                 (960, 350, 0.42, (0.17, 0.15, 0.13), "bone_grey"),
                                 (775, 312, 0.48, (0.07, 0.08, 0.07), "bone"),
                                 (1020, 360, 0.36, (0.11, 0.13, 0.12), "bone_mid")):
    model.ellipsoid("crest", material, at(x, y, h), radii, 7, smooth=False)
for i, (x, y, wide) in enumerate(((835, 300, 0.055), (872, 308, 0.045), (905, 305, 0.05), (942, 302, 0.055))):
    tooth = at(x, y, 0.56)
    model.tube("crest_tooth", "vein" if i < 2 else "bone", [tooth - UP * 0.06, tooth + UP * 0.05, tooth + UP * 0.15],
               [wide, wide * 0.9, 0.006], 6, smooth=False)
for points, radius in (((((730, 325, 0.5), (660, 300, 0.60), (583, 249, 0.80))), 0.045),
                       (((825, 312, 0.55), (800, 270, 0.72), (784, 233, 0.86)), 0.03),
                       (((965, 320, 0.55), (968, 275, 0.74), (956, 234, 0.90)), 0.03),
                       (((985, 330, 0.5), (1060, 300, 0.60), (1134, 256, 0.78)), 0.042)):
    bar("crest_spine", "bone", points, [radius, radius * 0.8, 0.002], 7)
    bar("crest_spine_vein", "vein", [(x, y - 3, h + 0.02) for x, y, h in points], [radius * 0.45, radius * 0.5, 0.002], 5)
bar("trunk", "bone_mid", [(790, 365, 0.60), (815, 415, 0.52), (850, 455, 0.42), (888, 455, 0.38), (905, 425, 0.42),
                          (893, 398, 0.52), (862, 392, 0.56)],
    [0.075, 0.075, 0.068, 0.06, 0.052, 0.042, 0.02], 12)
bar("trunk", "bone_grey", [(860, 385, 0.6), (850, 350, 0.62), (890, 330, 0.62), (940, 335, 0.58)],
    [0.03, 0.04, 0.045, 0.03], 8)
bar("tusk", "bone", [(785, 385, 0.40), (730, 390, 0.34), (728, 415, 0.28), (755, 442, 0.20)], [0.02, 0.02, 0.018, 0.004], 7)
bar("tusk", "bone_grey", [(665, 375, 0.36), (695, 385, 0.32), (712, 428, 0.18)], [0.02, 0.022, 0.004], 7)
bar("crest_vein", "vein", [(620, 335, 0.42), (720, 322, 0.56), (800, 308, 0.62), (870, 312, 0.64)],
    [0.01, 0.016, 0.014, 0.01], 6)

# --- round turret, front right ---------------------------------------------------------------------------------
turret_parts = made()
TURRET = 0.95
turret = Wall([(0, 1170, 1345, 1208, 1392), (0.35, 1172, 1352, 1212, 1390), (0.7, 1160, 1378, 1210, 1375),
               (TURRET, 1155, 1386, 1212, 1366)], power=2.2)
turret.core(model, "turret_core", "crevice", 40)
turret.courses(model, "turret_panel", ("bone_mid", "bone_grey", "bone"), [0.03, 0.4, 0.72, 0.93], 0, 2 * np.pi, 0.24,
               0.04, seed=4)
TOP = [(1160, 1130), (1172, 1085), (1210, 1045), (1255, 1032), (1305, 1038), (1360, 1068), (1385, 1100), (1380, 1130),
       (1325, 1165),
       (1245, 1184), (1185, 1172)]
lid = spline([at(x, y, TURRET + 0.05) for x, y in TOP], 5) * [1, 0, 1]
middle = lid.mean(0)
model.solid("turret_top", "plate", np.vstack([middle + (lid - middle) * 0.95 + UP * (TURRET - 0.06),
                                              middle + (lid - middle) * 0.95 + UP * (TURRET + 0.02),
                                              np.tile(middle + UP * (TURRET + 0.02), (len(lid), 1))]),
                                              ring_faces(3, len(lid)), smooth=False)
hoop("turret_rim", "bone", lid, [(0.015, TURRET - 0.07), (0.02, TURRET + 0.03), (-0.005, TURRET + 0.06),
                                 (-0.045, TURRET + 0.06),
                                 (-0.055, TURRET), (-0.05, TURRET - 0.07)])
ink(model, "turret_vein", "vein", [(1250, 1075), (1235, 1120), (1212, 1155)], TURRET + 0.02, 0.012)
ink(model, "turret_vein", "vein", [(1215, 1062), (1250, 1075), (1262, 1095)], TURRET + 0.02, 0.014)
model.ellipsoid("turret_foot", "bone_mid", at(1262, 1385, 0.09), (0.14, 0.11, 0.10), 6, smooth=False)
bar("turret_vein", "vein", [(1385, 1185, 0.55), (1350, 1210, 0.62), (1295, 1240, 0.64)], [0.022, 0.024, 0.008], 6)
bar("turret_vein", "vein", [(1178, 1180, 0.90), (1205, 1215, 0.72), (1230, 1265, 0.48)], [0.012, 0.014, 0.012], 6)
sunk(turret_parts, lambda x, y: np.full(x.shape, 0.6))

# --- horn beside the blade ---------------------------------------------------------------------------------------
bar("horn", "bone_mid", [(1248, 925, 0.05), (1262, 850, 0.22), (1272, 740, 0.36), (1290, 660, 0.40), (1335, 620, 0.32)],
    [0.012, 0.035, 0.042, 0.05, 0.07], 8)
model.ellipsoid("ring_shoulder", "bone", at(1330, 590, 0.36), (0.10, 0.07, 0.14), 10)

# --- blade: a tall translucent slab, planted by its point and leaning a little back -------------------------------------
blade_parts = made()
LEAN = np.radians(10)
planted = at(1240, 884, PIT)
climb = np.array([0, np.cos(LEAN), -np.sin(LEAN)])
facing = np.array([0, np.sin(LEAN), np.cos(LEAN)])


def on_blade(x, y, front=0.0):
    """Where a sprite pixel falls on the blade's plane."""
    rise = (884 - y) / 384 / (at.cos * climb[1] - at.sin * climb[2])
    return planted + [(x - 1240) / 384, 0, 0] + climb * rise + facing * front


BLADE = [(1240, 884), (1212, 835), (1183, 765), (1172, 600), (1167, 470), (1160, 280), (1246, 60), (1285, 45),
         (1370, 155), (1352, 270),
         (1290, 348), (1352, 353), (1336, 535), (1272, 598), (1264, 790), (1250, 878)]
middle = np.mean(BLADE, 0)
faces = [np.array([on_blade(*(middle + (np.array(p) - middle) * grow), front) for p in BLADE])
         for grow, front in ((0.95, -0.05), (1, -0.025), (1, 0.025), (0.95, 0.05))]
stack(model, "blade", "team", faces, BLADE)
model.tube("blade_line", "team_line", [on_blade(*p, 0.05) for p in ((1262, 75), (1184, 282), (1186, 480), (1200, 760))],
           0.006, 5)
sunk(blade_parts)

model.save(HERE / "barracks1b0.glb")
