#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Barracks level 1 (barracks0b0), modelled by hand from its HD sprite.

`at(x, y, height)` takes a pixel of the 512 px HD sprite enlarged to 1536 px, and a
height in map tiles, so a part moves by pointing at a new place in the art. The back
is invented: the sprite does not show it. README.md beside this file has the steps.

barracks2b0.py stands the same rock tower in its own arena and barracks1b0.py uses the
helpers, so rebuild those two after changing `tower` or a helper.

    python content-src/gfx/authored/buildings/barracks0b0.py    # rewrites barracks0b0.glb
"""
import sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[3] / "tools/artwork"))
from building_mesh import Model, SpriteView, ring_faces, unit  # noqa: E402

at = SpriteView(1536, tiles=4)
UP = np.array([0.0, 1, 0])
FLOOR = 0.23   # top of the sand disc
LEDGE = 2.40   # top of the tower's walls, seen through the notch in the roof
ROOF = 2.58    # top of the roof slab


# --- helpers ---------------------------------------------------------------------------

def triangulate(outline):
    """Ear clipping: triangles (index triples) filling a simple 2D outline."""
    points = np.asarray(outline, float)

    def turn(a, b, c):
        return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])

    x, y = points.T
    left = list(range(len(points)))
    if (x * np.roll(y, -1) - y * np.roll(x, -1)).sum() < 0:
        left.reverse()
    faces = []
    while len(left) > 3:
        best = None
        for i in range(len(left)):
            a, b, c = left[i - 1], left[i], left[(i + 1) % len(left)]
            pa, pb, pc = points[[a, b, c]]
            if turn(pa, pb, pc) <= 1e-12:
                continue
            if any(turn(pa, pb, points[k]) >= 0 and turn(pb, pc, points[k]) >= 0 and turn(pc, pa, points[k]) >= 0
                   for k in left if k not in (a, b, c)):
                continue
            longest = max(np.linalg.norm(pa - pb), np.linalg.norm(pb - pc), np.linalg.norm(pc - pa))
            if best is None or longest < best[0]:
                best = longest, i, (a, b, c)
        if best is None:  # only slivers are left
            break
        faces.append(best[2])
        del left[best[1]]
    return faces + [tuple(left[:3])]


def inset(outline, distance):
    """A 2D outline moved inward."""
    points = np.asarray(outline, float)
    x, y = points.T
    side = np.sign((x * np.roll(y, -1) - y * np.roll(x, -1)).sum())
    before, after = unit(points - np.roll(points, 1, 0)), unit(np.roll(points, -1, 0) - points)
    normal = unit(np.stack([-(before + after)[:, 1], (before + after)[:, 0]], 1))
    return points + side * distance * normal


def stack(model, name, material, rings, flat):
    """A flat-shaded solid through rings of points; the 2D outline `flat` says how to fill the ends."""
    count = len(flat)
    x, y = np.asarray(flat, float).T
    order = 1 if (x * np.roll(y, -1) - y * np.roll(x, -1)).sum() > 0 else -1
    faces, last = ring_faces(len(rings), count), (len(rings) - 1) * count
    for triangle in triangulate(flat):
        a, b, c = triangle[::order]
        faces += [(a, b, c), (last + c, last + b, last + a)]
    model.solid(name, material, np.concatenate(rings), faces, smooth=False)


def ground(y):
    """World depth of the ground under a sprite row."""
    return at(0, y)[2]


class Wall:
    """A rounded box whose section changes with height, for tracing a wall's stones.
    `sections`: (height, left and right sprite columns, back and front sprite rows on the ground).
    Everything is moved by `offset`; nothing reaches below the height `floor`, given before that move."""

    def __init__(self, sections, power, offset=(0, 0, 0), floor=None):
        rows = np.array([(h, at(a, 0)[0], at(b, 0)[0], ground(c), ground(d)) for h, a, b, c, d in sections])
        self.heights, self.power, self.offset = rows[:, 0], power, np.array(offset, float)
        self.floor = self.heights[0] if floor is None else floor
        self.middle = np.stack([rows[:, 1] + rows[:, 2], rows[:, 3] + rows[:, 4]], 1) / 2
        self.half = np.stack([rows[:, 2] - rows[:, 1], rows[:, 4] - rows[:, 3]], 1) / 2

    def section(self, height):
        def pick(values):
            return np.stack([np.interp(height, self.heights, values[:, k]) for k in (0, 1)], -1)
        return pick(self.middle), pick(self.half)

    def reach(self, points, grow):
        """1 on the wall, less inside it."""
        middle, half = self.section(points[..., 1])
        return (np.abs((points[..., [0, 2]] - middle) / (half + grow)) ** self.power).sum(-1) ** (1 / self.power)

    def around(self, turn, height, grow=0.0):
        """Points on the wall; `turn` 0 faces right, a quarter turn faces the viewer."""
        turn, height = np.broadcast_arrays(np.asarray(turn, float), height)
        middle, half = self.section(height)
        way = np.stack([np.cos(turn), np.sin(turn)], -1)
        flat = middle + (half + grow) * way / (np.abs(way) ** self.power).sum(-1, keepdims=True) ** (1 / self.power)
        return np.stack([flat[..., 0], height, flat[..., 1]], -1)

    def seen(self, outline, grow=0.0):
        """Where sprite pixels fall on the wall, or the nearest their line of sight comes to it."""
        heights, out = np.linspace(self.heights[-1], self.heights[0], 500), []
        for x, y in outline:
            points = at(x, y) + heights[:, None] * (at(0, 0, 1) - at(0, 0))
            reach = self.reach(points, grow)
            hit = np.argmax(reach <= 1) if (reach <= 1).any() else np.argmin(reach)
            point = points[hit]
            if hit == len(heights) - 1:  # past the wall's foot: stand it on the floor, close by
                middle, half = self.section(point[1])
                point[2] = min(point[2], middle[1] + half[1] + max(grow, 0) + 0.06)
            out.append(point)
        return np.array(out)

    def away(self, points):
        """Level outward direction at points on the wall."""
        middle, half = self.section(points[:, 1])
        offset = (points[:, [0, 2]] - middle) / half
        slope = np.sign(offset) * np.abs(offset) ** (self.power - 1) / half
        return unit(np.stack([slope[:, 0], 0 * slope[:, 0], slope[:, 1]], 1))

    def stone(self, model, name, material, outline, thick, place=None, bevel=3):
        """A block standing `thick` proud of the wall. `outline` is in sprite pixels unless
        `place(outline, grow)` maps some other 2D outline onto the wall."""
        if place is None:
            place, outline = self.seen, inset(outline, -3)
        side, face = place(outline, thick - 0.014), place(inset(outline, bevel), thick)
        root = side - self.away(side) * (thick + 0.03)
        if face[:, 1].max() > self.floor + 0.05:
            rings = [np.maximum(ring, [-99, self.floor, -99]) + self.offset for ring in (root, side, face)]
            stack(model, name, material, rings, outline)

    def core(self, model, name, material, sides=72):
        turn = np.linspace(0, 2 * np.pi, sides, endpoint=False)
        # clear of the stones along the top
        heights = np.r_[self.floor, self.heights[self.heights > self.floor][:-1], self.heights[-1] - 0.03]
        rings = [self.around(turn, h) + self.offset for h in heights]
        ends = [np.tile(self.offset + np.insert(self.section(h)[0], 1, h), (sides, 1)) for h in heights[[0, -1]]]
        model.solid(name, material, np.concatenate([ends[0], *rings, ends[1]]), ring_faces(len(rings) + 2, sides))

    def courses(self, model, name, materials, heights, start, end, width, thick, seed):
        """Rough courses of blocks between two turns, for the sides the sprite does not show."""
        rng = np.random.default_rng(seed)
        for low, high in zip(heights, heights[1:]):
            count = max(round((end - start) * self.section(low)[1].mean() * 1.2 / width), 1)
            cuts = np.linspace(start, end, count + 1)
            cuts[1:-1] += rng.uniform(-0.25, 0.25, count - 1) * (end - start) / count
            tops = cuts + rng.uniform(-0.2, 0.2, count + 1) * (end - start) / count  # leaning joints
            for a, b, c, d in zip(cuts, cuts[1:], tops, tops[1:]):
                gap, tilt = 0.018, rng.uniform(-0.05, 0.05, 4) * np.repeat([low > heights[0], high < heights[-1]], 2)
                outline = np.r_[np.linspace((a + gap, low + 0.02 + tilt[0]), (b - gap, low + 0.02 + tilt[1]), 5),
                                np.linspace((d - gap, high - 0.025 + tilt[2]), (c + gap, high - 0.025 + tilt[3]), 5)]
                self.stone(model, name, materials[rng.integers(len(materials))], outline, thick * rng.uniform(0.6, 1.5),
                           lambda o, grow: self.around(*np.asarray(o).T, grow), bevel=0.012)


def plate(model, name, material, outline, top, bottom, offset=(0, 0, 0)):
    """A slab with vertical sides, traced at its top."""
    face = np.array([at(x, y, top) for x, y in outline]) + offset
    stack(model, name, material, [face + UP * (bottom - top), face], outline)


def ink(model, name, material, line, height, width=0.011, offset=(0, 0, 0)):
    """A crack: a low ridge drawn along sprite pixels on a level surface."""
    path = np.array([at(x, y, height) for x, y in line]) + offset
    model.tube(name, material, path, np.r_[np.full(len(path) - 1, width), width * 0.4], 4, flatten=UP, smooth=False)


def arc_band(model, name, material, outer, inner, start, end, height, offset=(0, 0, 0), thick=0.014):
    """Part of the painted ring: between two ellipses (centre x, y, radii) in sprite pixels."""
    turn = np.radians(np.linspace(start, end, 40))
    edges = [[at(cx + rx * np.cos(t), cy + ry * np.sin(t), height) for t in turn] for cx, cy, rx, ry in (outer, inner)]
    a, b = (np.array(e) + offset for e in edges)
    rings = np.stack([a - UP * 0.02, a + UP * thick, b + UP * thick, b - UP * 0.02], 1)
    faces = ring_faces(len(turn), 4) + [(0, 1, 2), (0, 2, 3)] + [(156 + p, 156 + q, 156 + r) for p, q,
                                                                 r in ((2, 1, 0), (3, 2, 0))]
    model.solid(name, material, rings.reshape(-1, 3), faces, smooth=False)


# --- the rock tower --------------------------------------------------------------------
WALL = [  # height, left and right columns, back and front rows on the ground
    (FLOOR - 0.02, 598, 1030, 800, 1162), (0.69, 575, 1068, 800, 1160), (1.0, 564, 1082, 805, 1158),
    (1.4, 545, 1088, 810, 1156), (1.7, 505, 1052, 840, 1156), (2.1, 458, 1018, 850, 1158), (LEDGE, 432, 1036, 855, 1158)]
ROOF_EDGE = [
    (325, 455), (483, 325), (550, 265), (640, 290), (697, 318), (703, 290), (840, 182), (1088, 345), (1012, 495),
    (1102, 608), (950, 650), (838, 705), (800, 640), (750, 598), (762, 535), (715, 475), (655, 515), (645, 595), (465, 620)]
ROOF_CRACKS = [
    [(483, 325), (530, 362), (600, 390), (635, 365)], [(697, 320), (695, 345), (745, 450)],
    [(840, 185), (832, 270), (790, 300)],
    [(832, 270), (830, 300)], [(930, 250), (910, 300), (950, 355), (995, 365), (1040, 325)], [(995, 365), (1000, 400)],
    [(810, 330), (810, 400), (760, 460)], [(560, 415), (610, 465), (630, 500)], [(490, 490), (560, 485), (610, 465)],
    [(780, 500), (830, 540), (832, 600)], [(850, 490), (940, 485)], [(905, 605), (930, 640)], [(400, 400), (450, 450)],
    [(560, 270), (545, 300), (500, 320)], [(870, 420), (850, 450), (900, 470)], [(960, 520), (1010, 560), (1080, 590)]]
# Every stone of the front wall: how far it stands out, its material and its outline.
STONES = [
    (0.07, "sand", [(430, 700), (455, 680), (480, 705), (515, 722), (532, 750), (530, 780), (480, 772), (433, 745)]),
    (0.06, "rock", [(447, 775), (540, 795), (540, 870), (548, 915), (532, 905), (522, 870), (510, 858), (465, 848)]),
    (0.07, "rock_light", [(530, 690), (545, 665), (597, 655), (605, 690), (625, 715), (710, 722), (695, 743), (650, 742),
                          (600, 725), (560, 715)]),
    (0.06, "rock", [(572, 735), (640, 752), (685, 765), (688, 785), (620, 775), (575, 760)]),
    (0.07, "rock_light", [(700, 765), (735, 730), (770, 745), (735, 775), (700, 790)]),
    (0.06, "rock", [(568, 775), (660, 797), (655, 840), (590, 872), (575, 810)]),
    (0.08, "rock", [(612, 682), (730, 705), (728, 722), (690, 712), (632, 708)]),
    (0.08, "rock_light", [(745, 705), (800, 722), (825, 738), (745, 728)]),
    (0.07, "rock", [(670, 805), (735, 795), (735, 825), (700, 842), (672, 825)]),
    (0.05, "rock", [(752, 785), (803, 782), (810, 850), (806, 905), (818, 920), (812, 1000), (780, 1030), (730, 1040),
                    (705, 1015), (680, 1015), (700, 995), (735, 975), (760, 960), (778, 915), (778, 845), (752, 832)]),
    (0.07, "rock_light", [(818, 755), (905, 720), (912, 765), (950, 785), (955, 800), (830, 838), (818, 815)]),
    (0.06, "rock", [(925, 725), (1000, 690), (1003, 800), (1022, 860), (1018, 885), (1005, 895), (985, 870), (965, 830),
                    (965, 780), (935, 758)]),
    (0.05, "rock_dark", [(1012, 685), (1055, 675), (1055, 705), (1015, 722)]),
    (0.05, "rock_dark", [(1022, 730), (1055, 718), (1052, 765), (1040, 790), (1035, 740)]),
    (0.08, "sand", [(830, 852), (940, 825), (838, 875)]),
    (0.06, "rock_light", [(852, 885), (940, 838), (942, 870), (925, 885), (925, 960), (950, 985), (962, 1010), (940, 1000),
                          (915, 1005), (880, 1035), (825, 1045), (822, 1010), (838, 1000), (838, 925), (850, 905)]),
    (0.06, "rock", [(962, 850), (1000, 905), (1000, 995), (965, 1015), (962, 960)]),
    (0.06, "rock", [(1010, 915), (1022, 905), (1022, 1000), (1015, 1055), (985, 1090), (965, 1090), (965, 1040),
                    (1005, 1012)]),
    (0.07, "rock", [(1030, 855), (1070, 850), (1100, 905), (1085, 912), (1035, 935)]),
    (0.09, "sand", [(1040, 940), (1060, 920), (1092, 912), (1087, 930), (1038, 962)]),
    (0.06, "rock_dark", [(1040, 985), (1098, 940), (1085, 1025), (1055, 1045), (1050, 1085), (1035, 1105), (1035, 1125),
                         (1000, 1130), (1000, 1110), (1030, 1060), (1035, 1010)]),
    (0.06, "rock_dark", [(605, 900), (612, 960), (640, 1010), (625, 1045), (610, 1000), (602, 940)]),
    (0.06, "rock", [(625, 895), (665, 870), (695, 1000), (672, 1005), (650, 950)]),
    (0.05, "rock_light", [(672, 850), (688, 855), (690, 890), (728, 970), (718, 985), (705, 965)]),
    (0.05, "rock_dark", [(550, 938), (570, 930), (600, 965), (600, 985)]),
    (0.08, "sand", [(552, 1025), (570, 1005), (595, 1000), (602, 1028)]),
    (0.06, "rock_dark", [(562, 1040), (602, 1042), (598, 1085), (608, 1130), (592, 1125), (585, 1092), (570, 1080)]),
    (0.05, "rock_dark", [(640, 1055), (660, 1055), (660, 1095), (680, 1145), (625, 1140), (622, 1110)]),
    (0.10, "rock", [(665, 1030), (700, 1030), (730, 1050), (730, 1062), (662, 1062)]),
    (0.13, "sand", [(672, 1066), (728, 1066), (728, 1090), (672, 1090)]),
    (0.12, "rock_light", [(680, 1103), (700, 1110), (725, 1102), (718, 1150), (712, 1190), (695, 1190), (690, 1150)]),
    (0.05, "rock_dark", [(735, 1125), (758, 1125), (760, 1160), (732, 1158)]),
    (0.05, "rock", [(776, 1050), (790, 1060), (815, 1085), (840, 1085), (842, 1155), (795, 1172), (778, 1160)]),
    (0.12, "sand", [(850, 1050), (905, 1022), (930, 1045), (935, 1070), (888, 1090)]),
    (0.09, "rock_dark", [(852, 1080), (872, 1100), (870, 1190), (850, 1160)]),
    (0.14, "rock_light", [(884, 1108), (930, 1092), (930, 1135), (908, 1180), (903, 1207), (878, 1207)]),
    (0.09, "rock", [(940, 1085), (955, 1060), (958, 1110), (940, 1160), (922, 1195), (918, 1180), (938, 1140)]),
    (0.06, "rock_dark", [(968, 1110), (975, 1165), (945, 1170), (950, 1140)]),
    (0.07, "rock", [(990, 1120), (1000, 1105), (1010, 1180), (992, 1180)])]


def tower(model, offset=(0, 0, 0), floor=FLOOR - 0.02):
    """The rock tower and its roof, moved by `offset` and standing on `floor` (a height before that move)."""
    offset = np.array(offset, float)
    wall = Wall(WALL, power=5, offset=offset, floor=floor)
    wall.core(model, "tower_core", "crevice")
    for thick, material, outline in STONES:
        wall.stone(model, "tower_stone", material, outline, thick)
    wall.courses(model, "tower_stone", ("rock", "rock_light", "rock_dark"),
                 [floor + 0.02, *(h for h in (0.72, 1.12, 1.55, 1.98, 2.38) if h > floor + 0.2)],
                 np.radians(-222), np.radians(42), 0.42, 0.06, seed=3)
    # The roof: a cracked slab on a slightly smaller, darker one, both open at the notch.
    plate(model, "roof_rim", "roof_side", ROOF_EDGE, ROOF - 0.012, ROOF - 0.16, offset)
    plate(model, "roof", "roof", inset(ROOF_EDGE, 7), ROOF, ROOF - 0.05, offset)
    plate(model, "roof_shade", "crevice", inset(ROOF_EDGE, 16), ROOF - 0.15, ROOF - 0.195, offset)
    for line in ROOF_CRACKS:
        ink(model, "roof_crack", "roof_ink", line, ROOF, 0.010, offset)
    # What the notch shows: a sand ledge on the wall's top, in front of a dark cleft.
    plate(model, "ledge", "sand", [(612, 655), (675, 632), (692, 552), (715, 532), (738, 560), (745, 608), (800, 655),
                                   (828, 712), (735, 684), (612, 672)], LEDGE + 0.02, LEDGE - 0.12, offset)
    outer, inner = (716, 471, 283, 161), (722, 467, 233, 135)
    arc_band(model, "ring", "team", outer, inner, -88, 74, ROOF, offset)
    arc_band(model, "ring", "team", outer, inner, 105, 264, ROOF, offset)


MATERIALS = {
    "sand": ((214, 196, 134), 0.95),
    "sand_side": ((176, 146, 92), 0.95),
    "sand_ink": ((158, 122, 62), 0.95),
    "gold_rock": ((200, 138, 48), 0.7),
    "rock": ((172, 110, 73), 0.9),
    "rock_light": ((190, 125, 85), 0.9),
    "rock_dark": ((152, 94, 61), 0.9),
    "crevice": ((44, 28, 22), 1.0),
    "roof": ((200, 98, 56), 0.85),
    "roof_side": ((172, 98, 66), 0.85),
    "roof_ink": ((120, 44, 28), 0.9),
    "team": ((60, 205, 85), 0.5),
}

if __name__ == "__main__":
    model = Model("barracks_level_1", MATERIALS)

    # --- sand disc -----------------------------------------------------------------------
    DISC = [  # its top edge, clockwise from the back
        (780, 131), (960, 148), (1110, 195), (1240, 250), (1330, 318), (1348, 372), (1335, 405), (1400, 412), (1450, 450),
        (1488, 530), (1515, 640), (1515, 770), (1495, 860), (1452, 955), (1395, 1045), (1300, 1120), (1160, 1175),
        (1128, 1178), (1120, 1205), (1110, 1188), (1010, 1230), (880, 1262), (740, 1280), (640, 1262), (612, 1235),
        (600, 1245),
        (505, 1200), (497, 1175), (488, 1190), (405, 1155), (394, 1110), (380, 1140), (268, 1062), (250, 1010), (232, 1045),
        (150, 925), (100, 830), (58, 690), (52, 610), (75, 500), (112, 415), (200, 335), (290, 270), (410, 205), (560, 155),
        (660, 137)]
    top = np.array([at(x, y, FLOOR) for x, y in DISC])
    middle = top.mean(0) * [1, 0, 1]

    def disc(scale, height):
        """The disc's outline, scaled about its middle, at a height."""
        return middle + (top * [1, 0, 1] - middle) * scale + UP * height

    stack(model, "disc_side", "sand_side", [disc(1.035, 0), disc(1.03, 0.04), disc(1.008, 0.16), disc(0.99, 0.205)], DISC)
    stack(model, "disc", "sand", [disc(0.99, 0.19), disc(0.99, 0.206), disc(0.96, FLOOR)], DISC)
    for line in (
            [(272, 300), (238, 400), (172, 640), (215, 800), (250, 1000)],
            [(270, 420), (262, 615), (335, 735), (430, 950), (432, 1010),
                                                                          (392, 1025), (394, 1110)],
            [(405, 250), (422, 300)], [(512, 1100), (500, 1170)], [(1130, 290), (1128, 480)], [(1135, 1020), (1125, 1170)],
            [(1272, 380), (1265, 460)], [(1245, 630), (1235, 730), (1248, 740)], [(1335, 660), (1325, 800)],
            [(1388, 460), (1386, 580)],
            [(1240, 460), (1225, 550)], [(785, 150), (786, 190)], [(728, 150), (736, 172)],
            [(668, 165), (672, 215), (712, 195), (730, 245)],
            [(1200, 610), (1170, 670)], [(1105, 215), (1100, 340)], [(1410, 600), (1410, 690)]):
        ink(model, "disc_crack", "sand_ink", line, FLOOR, 0.013)
    model.boulder("disc_rock", "gold_rock", at(1278, 990, FLOOR), (0.05, 0.05, 0.07), seed=3)
    model.boulder("disc_rock", "sand_side", at(1390, 470, FLOOR - 0.02), (0.09, 0.07, 0.07), seed=8)

    # --- tower -----------------------------------------------------------------------------
    tower(model)

    # --- stones on the grass ----------------------------------------------------------------
    for i, (x, y, across, deep) in enumerate(((113, 60, 20, 15), (278, 66, 22, 20), (115, 200, 46, 38), (366, 1370, 21, 20),
                                              (142, 1434, 46, 40), (438, 1498, 19, 16), (1150, 1460, 28, 24))):
        model.boulder("loose_rock", "gold_rock", at(x, y), (across / 384, 0.055 + deep / 900, deep / 384), seed=20 + i)

    model.save(HERE / "barracks0b0.glb")
