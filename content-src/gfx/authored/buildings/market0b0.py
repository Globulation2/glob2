#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Market (market0b0), modelled by hand from its HD sprite.

`at(x, y, height)` takes a pixel of the 384 px wide HD sprite enlarged to 1152 px, and
a height in map tiles, so a part moves by pointing at a new place in the art. It is three
open hide drums, each with a cloth stretched over its mouth and pinned down with bolts.
The back is invented. README.md beside this file has the steps.

    python content-src/gfx/authored/buildings/market0b0.py    # rewrites market0b0.glb
"""
import sys
from pathlib import Path

import numpy as np
from scipy.spatial import cKDTree

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[3] / "tools/artwork"))
from building_mesh import Model, SpriteView, ring_faces, spline, unit  # noqa: E402

at = SpriteView(1152, tiles=3)
model = Model("market", {
    "hide": ((172, 126, 62), 0.8),
    "hide_light": ((214, 174, 112), 0.7),
    "hide_dark": ((108, 66, 26), 0.9),
    "bark": ((78, 58, 42), 0.95),
    "team": ((60, 205, 85), 0.6),
    "ink": ((30, 112, 46), 0.7),
    "bolt": ((186, 186, 192), 0.3),
    "bolt_dark": ((66, 62, 62), 0.6),
})
UP = np.array([0.0, 1, 0])
ROLL = 0.062  # half the thickness of the rolled rim


def away(degrees):
    """Direction from a drum's middle: 0 faces the viewer, 90 the right."""
    a = np.radians(degrees)
    return np.stack([np.sin(a), 0 * a, np.cos(a)], -1)


def ribbon(name, material, path, across, half, thick=0.012):
    """A flat strip along a path, `half` as wide (one per point) along the direction `across`."""
    path, half = np.asarray(path, float), np.broadcast_to(half, len(path))[:, None]
    side = np.broadcast_to(across, path.shape) * half
    normal = unit(np.cross(np.gradient(path, axis=0), side)) * thick
    rings = np.stack([path + side + normal, path + normal * 1.6, path - side + normal, path - side - normal,
                      path + side - normal], 1)
    last = (len(path) - 1) * 5
    faces = ring_faces(len(path), 5) + [f for i in (1, 2, 3) for f in ((0, i, i + 1), (last, last + i + 1, last + i))]
    model.solid(name, material, rings.reshape(-1, 3), faces)


class Drum:
    """A hollow drum: mouth centre and radius, ground centre and radius, as pixels and tiles.
    `folds` are creases (negative) and ridges in its hide: (depth, width, path on the art)."""
    AROUND = 120

    def __init__(self, mouth, mouth_radius, ground, ground_radius, height, belly, folds=()):
        self.height, self.belly = height, belly
        self.top, self.low = at(*mouth, height), at(*ground)
        self.radii = ground_radius, mouth_radius
        self.folds = [(depth, width, cKDTree(spline([self.wall_at(x, y) for x, y in path], 24, closed=False)))
                      for depth, width, path in folds]

    def middle(self, height):
        return self.low + (self.top - self.low) * np.reshape(height, (-1, 1)) / self.height

    def radius(self, height):
        t = np.asarray(height) / self.height
        return self.radii[0] + (self.radii[1] - self.radii[0]) * t + self.belly * np.sin(np.pi * t) - 0.05 * (1 - t) ** 12

    def wall(self, degrees, height, out=0.0):
        degrees, height = np.broadcast_arrays(np.atleast_1d(degrees).astype(float), height)
        return self.middle(height) + away(degrees) * (self.radius(height) + out)[:, None]

    def wall_at(self, x, y, out=0.0):
        """The point of the front wall drawn at a pixel."""
        height = np.linspace(0, self.height, 400)
        across = at(x, y)[0] - self.middle(height)[:, 0]
        depth = np.sqrt(np.clip((self.radius(height) + out) ** 2 - across**2, 0, None))
        point = np.column_stack([across + self.middle(height)[:, 0], height, self.middle(height)[:, 2] + depth])
        seen = np.array([at(x, y, h)[2] for h in height])
        return point[np.argmin(np.abs(point[:, 2] - seen))]

    def body(self):
        turn, heights = np.linspace(0, 360, self.AROUND, endpoint=False), np.linspace(0, self.height, int(self.height * 23))
        points = np.concatenate([self.wall(turn, h) for h in heights])
        outward = np.tile(away(turn), (len(heights), 1))
        push = 0.008 * np.sin(np.radians(np.tile(turn, len(heights)) * 5) + points[:, 1] * 4)
        push *= np.sin(np.pi * points[:, 1] / self.height)
        for depth, width, path in self.folds:
            push += depth * np.exp(-(path.query(points)[0] / width) ** 2)
        faces = np.array(ring_faces(len(heights), self.AROUND))[:, ::-1]
        model.add("drum_wall", "hide", points + outward * push[:, None], faces)
        floor = self.height * 0.45
        inner = [self.wall(turn, h, -0.07) for h in np.linspace(self.height, floor, 4)]
        inner.append(np.repeat(self.middle(floor), self.AROUND, 0))
        model.add("drum_inside", "hide_dark", np.concatenate(inner), np.array(ring_faces(5, self.AROUND)))
        model.tube("drum_foot", "bark", self.wall(turn[::2], 0.0) + UP * 0.03, 0.028, 7, closed=True)

    def rim(self, start, end):
        """A roll of hide along part of the mouth, thin at its ends."""
        turn = np.linspace(start, end, max(int((end - start) / 5), 8))
        swell = 1 + 0.05 * np.sin(np.radians(turn) * 7)
        path = self.wall(turn, self.height, -0.052) + UP * 0.01
        fade = np.clip(np.minimum(turn - start, end - turn) / 7, 0, 1)
        model.tube("rim", "hide_light", path, ROLL * swell * (0.72 + 0.28 * np.sqrt(fade)), 10)

    def cloth(self, outline, sag, tabs):
        """The cloth over the mouth: its traced outline, then tabs over the rim to a bolt each:
        (bolt x, y, height, width at the rim, width at the bolt)."""
        lift = self.height + ROLL + 0.025
        edge = spline([at(x, y, lift) for x, y in outline], 6)
        middle, count, rows = self.top * [1, 0, 1] + UP * lift, len(edge), np.linspace(0, 1, 7)
        reach = np.linalg.norm((edge - middle) / self.radii[1], axis=1)
        rings = []
        for t in rows:  # it dips in the middle, and its free edges turn down
            fall = sag * (1 - t**2) + 0.05 * t**6 * np.clip(1 - reach, 0, 0.3) / 0.3
            rings.append(middle + (edge - middle) * t - UP * fall[:, None])
        top = np.concatenate(rings)
        under = top - UP * 0.02
        size = len(top)
        sheet = np.array(ring_faces(len(rows), count))
        skirt = [f for i in range(count) for f in ((size - count + i, size - count + (i + 1) % count, 2 * size - count + i),
                                                   (size - count + (i + 1) % count, 2 * size - count + (i + 1) % count,
                                                    2 * size - count + i))]
        a, b, c = top[sheet[count * 3]]
        if np.cross(b - a, c - a)[1] < 0:
            sheet = sheet[:, ::-1]
        model.add("cloth", "team", top, sheet)
        model.add("cloth", "team", under, sheet[:, ::-1])
        model.solid("cloth", "team", np.concatenate([top, under]), skirt)
        for x, y, height, wide, narrow in tabs:
            bolt = at(x, y, height)
            out = unit((bolt - middle) * [1, 0, 1])
            across = np.cross(UP, out)
            brink = middle * [1, 0, 1] + out * self.radii[1]
            over = [brink - out * 0.20 + UP * (lift - 0.05), brink - out * 0.05 + UP * (lift - 0.006)]
            if height < lift:
                over.append(brink + out * 0.045 + UP * (lift - 0.075))
            end = [bolt - out * 0.02] if height < lift else [bolt - out * 0.02, bolt + UP * 0.17]  # one is tied up to a post
            path = spline([*over, *end], 6, closed=False)
            ribbon("cloth_tab", "team", path, across, np.interp(np.linspace(0, 1, len(path)), (0, 0.45, 1),
                                                                (wide, wide * 0.85, narrow)))
            pin(bolt, out if height < lift else unit(out * -0.2 + UP * 0.9 + away(0) * 0.6))

    def patch(self, degrees, heights, material="team", out=0.018):
        """A cloth panel hung against the wall."""
        turn, rise = np.linspace(*degrees, 14), np.linspace(*heights, 16)
        rows = []
        for h in rise:
            edge = np.r_[0, np.full(12, out), 0]
            rows.append(self.wall(turn, h, edge + 0.004 * np.sin(np.radians(turn) * 30) + 0.006))
        n = len(turn)
        faces = [f for i in range(len(rise) - 1) for j in range(n - 1)
                 for f in ((i * n + j, i * n + j + 1, (i + 1) * n + j + 1),
                           (i * n + j, (i + 1) * n + j + 1, (i + 1) * n + j))]
        model.add("hanging_cloth", material, np.concatenate(rows), faces)

    def draw(self, material, path, thick, out=0.012, name="wall_mark"):
        """A line drawn on the front wall."""
        points = np.array([self.wall_at(x, y, out) for x, y in path])
        curve = spline(points, 5, closed=False) if len(points) > 2 else np.linspace(points[0], points[1], 6)
        model.tube(name, material, curve, thick, 6, flatten=unit((curve - self.low) * [1, 0, 1]))

    def ink(self, path, thick, sag, closed=False):
        """A line painted on the cloth."""
        points = []
        for x, y in spline(path, 4, closed=closed):
            p = at(x, y, self.height + ROLL + 0.025)
            t = min(np.hypot(*(p - self.top)[[0, 2]]) / self.radii[1], 1)
            points.append(p - UP * (sag * (1 - t**2) - 0.004))
        model.tube("cloth_ink", "ink", points, thick, 6, flatten=UP, closed=closed)


def pin(point, out, size=0.05):
    """A bolt: a round head on a collar, pushed in along -`out`."""
    model.tube("bolt_shank", "bolt_dark", [point - out * 0.09, point + out * 0.02], 0.024, 8)
    model.tube("bolt_collar", "bolt_dark", [point - out * 0.005, point + out * 0.02], size * 1.12, 14)
    model.ellipsoid("bolt", "bolt", point + out * 0.04, size, 8)


# --- the big drum at the back ---------------------------------------------------------------------
SAG = 0.045
big = Drum((777, 390), 0.88, (797, 767), 0.845, 1.94, 0.015, [
    (-0.05, 0.08, [(525, 870), (560, 790), (640, 742), (740, 738), (835, 722)]),
    (0.03, 0.08, [(520, 690), (580, 680), (690, 715), (800, 712)]),
    (0.04, 0.09, [(830, 880), (930, 850), (1060, 830)]), (-0.04, 0.08, [(810, 940), (930, 910), (1050, 880)]),
    (0.04, 0.09, [(850, 1010), (950, 970), (1030, 920)]), (0.03, 0.08, [(925, 690), (990, 640), (1030, 600)]),
    (-0.04, 0.07, [(935, 720), (1000, 680), (1050, 640)])])
big.body()
for start, end in ((-93, -64), (-62, 15), (24, 124), (129, 157), (167, 226), (232, 262)):
    big.rim(start, end)
big.cloth([
    (545, 203), (620, 188), (700, 165), (790, 128), (842, 100), (875, 92), (912, 100), (922, 150), (1000, 193),
    (1055, 200), (1090, 228),
    (1078, 262), (1055, 320), (1038, 390), (1000, 480), (945, 575), (925, 640), (908, 676), (858, 680), (800, 668),
    (690, 646), (590, 602),
    (525, 600), (492, 572), (505, 500), (512, 400), (512, 290), (490, 248), (510, 215)], SAG, [
    (450, 285, 1.78, 0.10, 0.05), (490, 616, 1.62, 0.10, 0.05), (900, 778, 1.40, 0.10, 0.06), (1102, 212, 1.90, 0.10, 0.05),
    (877, 68, 2.24, 0.10, 0.10)])
model.tube("flag_post", "bark", [at(877, 60, 2.27) - UP * 0.75 - away(0) * 0.04, at(877, 45, 2.36) - away(0) * 0.05],
           [0.05, 0.04], 8)
big.patch((63, 80), (0.32, 1.92))
for path in ([(1112, 270, 1.96), (1128, 420, 1.62), (1134, 580, 1.10), (1128, 740, 0.48), (1118, 795, 0.28)],
             [(1122, 330, 1.9), (1140, 560, 1.15), (1132, 700, 0.6)]):
    path = spline([at(*p) for p in path], 6, closed=False)
    model.tube("side_pole", "hide_light", path, 0.026 + 0.007 * np.sin(np.arange(len(path)) * 1.7), 8, smooth=False)
for corner in ((788, 246), (988, 246), (966, 368), (794, 354)):
    big.ink([(corner[0] + 14 * np.cos(a), corner[1] + 13 * np.sin(a)) for a in np.linspace(0, 5, 7)], 0.016, SAG)
for path in ([(812, 256), (870, 260), (930, 258), (972, 256)], [(972, 262), (962, 300), (952, 345)],
             [(940, 368), (900, 356), (870, 362), (840, 346), (806, 354)], [(800, 264), (814, 300), (800, 338)],
             [(860, 256), (872, 234)], [(905, 256), (906, 232)], [(935, 256), (946, 240)], [(850, 352), (846, 376)],
             [(918, 362), (918, 392)]):
    big.ink(path, 0.014, SAG)
for path in ([(604, 436), (660, 412), (706, 354), (744, 418), (792, 448), (738, 462)],
             [(634, 450), (660, 500), (690, 530), (716, 490)],
             [(604, 436), (634, 450)], [(664, 390), (680, 404)], [(738, 462), (730, 480), (756, 498)]):
    big.ink(path, 0.018, SAG)

# --- the front drum ----------------------------------------------------------------------------------
front = Drum((632, 957), 0.49, (636, 1188), 0.475, 1.19, 0.022, [
    (0.022, 0.035, [(585, 1140), (572, 1230), (560, 1320)]), (-0.02, 0.03, [(610, 1150), (598, 1230), (590, 1320)]),
    (-0.022, 0.04, [(480, 1130), (560, 1150), (640, 1160), (740, 1150), (790, 1110)]),
    (-0.02, 0.05, [(765, 1170), (750, 1250), (720, 1310)])])
front.body()
for start, end in ((-24, 28), (42, 92), (106, 134), (145, 172), (188, 262), (282, 326)):
    front.rim(start, end)
front.cloth([
    (602, 790), (650, 794), (712, 838), (770, 850), (786, 872), (766, 893), (795, 920), (826, 950), (820, 985),
    (795, 1005), (768, 1055),
    (770, 1092), (735, 1094), (700, 1090), (620, 1104), (578, 1112), (536, 1100), (518, 1060), (498, 1000), (454, 945),
    (456, 915),
    (510, 872), (565, 818)], 0.03, [
    (531, 1206, 0.64, 0.075, 0.04), (779, 1148, 0.74, 0.05, 0.03), (414, 934, 1.27, 0.06, 0.035)])
model.tube("cloth_loop", "team", spline([at(x, y, 1.16) for x, y in ((822, 940), (848, 965), (838, 1000), (812, 1000))],
                                        6, closed=False),
           0.022, 7)
model.tube("cloth_loop", "team", spline([at(x, y, h) for x, y, h in ((448, 955, 1.2), (428, 985, 1.0),
                                                                     (432, 1020, 0.85))], 6,
                                       closed=False), 0.03, 7)
for path, thick in (([(655, 1195), (652, 1240), (625, 1290)], 0.008), ([(655, 1215), (680, 1250), (688, 1285)], 0.007),
                    ([(712, 1185), (722, 1230), (690, 1290), (650, 1305), (622, 1292)], 0.008),
                    ([(690, 1205), (660, 1260)], 0.007)):
    front.draw("hide_light", path, thick, 0.006)
for x, y in ((625, 1140), (662, 1136), (696, 1126)):
    model.ellipsoid("rim_knot", "hide_light", front.wall_at(x, y, 0.0), (0.045, 0.04, 0.035), 7)
star = [(686, 900), (694, 928), (722, 940), (694, 950), (680, 985), (672, 948), (640, 938), (672, 926)]
front.ink(star, 0.008, 0.03, closed=True)

# --- the left drum, with a price list on its front ------------------------------------------------------
left = Drum((252, 625), 0.50, (268, 879), 0.475, 1.31, 0.02, [
    (-0.02, 0.03, [(165, 830), (168, 900), (185, 1000)]), (-0.02, 0.03, [(368, 830), (372, 900), (358, 990)]),
    (0.02, 0.05, [(120, 830), (125, 920), (165, 1000)])])
left.body()
for start, end in ((29, 68), (80, 128), (136, 192), (203, 262), (278, 298), (304, 332)):
    left.rim(start, end)
left.cloth([
    (192, 470), (228, 468), (246, 496), (300, 515), (380, 526), (434, 546), (396, 580), (383, 640), (386, 695),
    (418, 735), (405, 765),
    (378, 748), (330, 735), (260, 762), (180, 766), (138, 760), (112, 765), (90, 738), (114, 715), (104, 680), (66, 655),
    (62, 602),
    (120, 580), (168, 540), (182, 500)], 0.03, [
    (24, 621, 1.31, 0.06, 0.045), (64, 806, 0.72, 0.055, 0.03), (433, 802, 0.76, 0.055, 0.03), (212, 452, 1.22, 0.05, 0.03)])
for x in (152, 352):  # the rolled rim ends in a knot either side of the counter
    model.ellipsoid("rim_knot", "hide_light", left.wall_at(x, 782, -0.03) + UP * 0.03, (0.066, 0.075, 0.06), 9)
left.patch((-24, 30), (0.20, 1.17))
for y in (850, 890, 936, 976):
    left.draw("ink", [(206, y + 6), (262, y + 2), (320, y - 5)], 0.012, 0.034, "price_line")
for x in (110, 385):
    left.draw("hide_light", [(x, 830), (x + 4, 890), (x + 14 if x < 200 else x - 12, 965)], 0.010, 0.008)
for path in ([(170, 815), (176, 905), (184, 990)], [(352, 812), (360, 905), (352, 990)],
             [(184, 992), (268, 1000), (352, 992)]):
    left.draw("hide_dark", path, 0.018, 0.012, "price_frame")
for path in ([(290, 570), (302, 600), (322, 640)], [(326, 575), (304, 604), (284, 636)]):
    left.ink(path, 0.011, 0.03)
left.ink([(182, 612), (192, 636), (218, 646), (192, 656), (182, 682), (172, 656), (146, 646), (172, 636)], 0.008, 0.03,
         closed=True)

model.save(HERE / "market0b0.glb")
