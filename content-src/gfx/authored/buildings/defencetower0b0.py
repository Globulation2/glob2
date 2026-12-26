#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Defence tower level 1 (defencetower0b0), modelled by hand from its HD sprite.

A tall earth mound gripped by stone claws, with a team-coloured gun lying in its top.
`at(x, y, height)` takes a pixel of the 272 px HD sprite enlarged to 1088 px, and a
height in map tiles. `on_mound(x, y)` finds the mound's surface under a pixel. The back
is invented: the sprite does not show it. README.md beside this file has the steps.

    python content-src/gfx/authored/buildings/defencetower0b0.py    # rewrites defencetower0b0.glb
"""
import sys
from pathlib import Path

import numpy as np
from scipy.spatial import Delaunay

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[3] / "tools/artwork"))
from building_mesh import Model, SpriteView, ring_faces, spline, unit  # noqa: E402

at = SpriteView(1088, tiles=2.125)
model = Model("defence_tower_level_1", {
    "earth_1": ((82, 43, 26), 0.95),
    "earth_2": ((106, 57, 35), 0.95),
    "earth_3": ((131, 74, 47), 0.95),
    "earth_4": ((152, 93, 64), 0.95),
    "earth_5": ((172, 116, 88), 0.95),
    "stone_light": ((168, 170, 174), 0.8),
    "stone_mid": ((116, 117, 122), 0.85),
    "stone_dark": ((88, 89, 94), 0.85),
    "white": ((240, 240, 240), 0.5),
    "wood": ((224, 112, 42), 0.6),
    "wood_light": ((250, 178, 92), 0.6),
    "bark": ((62, 52, 58), 0.8),
    "team": ((60, 205, 85), 0.3),
})
UP = np.array([0.0, 1, 0])
TOWARD = np.array([0, at.sin, at.cos])  # toward the viewer: moving along it keeps the pixel

# --- mound ------------------------------------------------------------------------------
# The drawn outline is 740 px wide and 710 high; a flat disc would be 639 high. The rest is height.
MOUND = np.array([0.72, 0.87, 0.72])  # radius, height, radius
middle = at(550, 521)


def on_mound(x, y, shell=1.0, side=1):
    """The mound's surface under a pixel (`shell` times its size): (point, outward normal).
    Pixels just off the mound land beside its outline. `side` -1 is the hidden far surface."""
    size = MOUND * shell
    start, ray = (at(x, y, 0) - middle) / size, TOWARD / size
    a, b, c = ray @ ray, start @ ray, start @ start - 1
    point = start + ray * (-b + side * np.sqrt(max(b * b - a * c, 0))) / a
    if point[1] < 0 and side < 0:  # under the mound
        return (middle + point * size) * [1, 0, 1], UP
    if point[1] < 0:
        return at(x, y, 0), unit(start * [1, 0, 1] + [0, 0.3, 0])
    return middle + point * size, unit(point / size)


def noise(points, seed, scale, waves=14):
    """Smooth noise, about -1 to 1."""
    rng = np.random.default_rng(seed)
    way = unit(rng.normal(size=(waves, 3))) * rng.uniform(0.6, 1.4, (waves, 1)) * scale
    return np.sin(points @ way.T + rng.uniform(0, 6.28, waves)).sum(1) / waves**0.5


ROWS, AROUND = 60, 170
turn = np.linspace(0, 2 * np.pi, AROUND, endpoint=False)
sphere = np.concatenate([np.stack([np.sin(p) * np.cos(turn), 0 * turn + np.cos(p), np.sin(p) * np.sin(turn)], 1)
                         for p in np.linspace(0, np.pi / 2, ROWS)])
lumps = 1 + 0.012 * noise(sphere, 3, 9) + 0.007 * noise(sphere, 5, 24)
model.solid("mound", "earth_3", middle + sphere * MOUND * lumps[:, None], ring_faces(ROWS, AROUND))
# One smooth surface, then its triangles shared out between five earth colours, darker to the right.
[(triangles, normals)] = model.parts.pop(("mound", "earth_3"))
spot = (triangles.mean(1) - middle) / MOUND
tone = np.digitize(0.45 * noise(spot, 11, 6) + 0.4 * noise(spot, 12, 15) - 0.9 * spot[:, 0], (-0.9, -0.3, 0.3, 0.9))
for i in range(5):
    model.parts[("mound", f"earth_{i + 1}")] = [(triangles[tone == i], normals[tone == i])]

# --- stone claws gripping the mound -------------------------------------------------------


def inside(points, outline):
    """Which 2D points lie inside a polygon."""
    a, b = outline, np.roll(outline, -1, 0)
    x, y = points[:, 0, None], points[:, 1, None]
    with np.errstate(divide="ignore", invalid="ignore"):
        cross = ((a[:, 1] > y) != (b[:, 1] > y)) & (x < (b[:, 0] - a[:, 0]) * (y - a[:, 1]) / (b[:, 1] - a[:, 1]) + a[:, 0])
    return cross.sum(1) % 2 == 1


def claw(material, outline, tip, thick=0.10, lift=0.07, step=11, over=False):
    """A rounded stone traced by its outline, lying on the mound; its `tip` stands clear.
    `over`: it goes on over the skyline and down the far side."""
    edge = spline(outline, 12)
    walked = np.r_[0, np.cumsum(np.linalg.norm(np.diff(edge, axis=0, append=edge[:1]), axis=1))]
    where = np.linspace(0, walked[-1], int(walked[-1] / step), endpoint=False)  # evenly spaced
    edge = np.stack([np.interp(where, walked, np.r_[edge[:, k], edge[0, k]]) for k in (0, 1)], 1)
    (left, top), (right, bottom) = edge.min(0), edge.max(0)
    x, y = np.meshgrid(np.arange(left, right, step), np.arange(top, bottom, step))
    grid = np.stack([x.ravel(), y.ravel()], 1)
    grid = grid[inside(grid, edge)]
    grid = grid[np.linalg.norm(grid[:, None] - edge[None], axis=2).min(1) > step * 0.55]
    flat = np.vstack([edge, grid])
    faces = Delaunay(flat).simplices
    faces = faces[inside(flat[faces].mean(1), edge)]
    a, b, c = np.moveaxis(flat[faces], 1, 0)
    turned = (b - a)[:, 0] * (c - a)[:, 1] - (b - a)[:, 1] * (c - a)[:, 0] > 0
    faces[turned] = faces[turned][:, ::-1]  # facing the viewer
    rim, n = len(edge), len(flat)
    depth = np.linalg.norm(flat[:, None] - edge[None], axis=2).min(1)
    bulge = np.sqrt(1 - (1 - np.minimum(depth / 48, 1)) ** 2)
    near = np.linalg.norm(flat[:, None] - flat[None], axis=2) < step * 1.7
    for _ in range(3):  # soften the ridge
        bulge[rim:] = (near @ bulge / near.sum(1))[rim:]
    reach = np.linalg.norm(flat - tip, axis=1)
    raised = (np.clip(1 - reach / reach.max(), 0, 1) ** 2 * lift)[:, None] * TOWARD

    def skin(side, push):
        """The outline laid on the mound's near or far side, pushed outward but never past the outline."""
        place = [on_mound(*p, 1.09 if over else 1.03, side) for p in flat]
        points, normals = (np.array(v) for v in zip(*place))
        facing = np.abs(normals @ TOWARD)[:, None]
        points += push[:, None] * (normals * facing + TOWARD * side * (1 - facing) * 0.4)
        points[:, 1] = np.maximum(points[:, 1], 0)
        return points

    if over:
        front, back = skin(1, 0.06 * bulge), skin(-1, 0.06 * bulge)
    else:
        front, back = skin(1, 0.012 + thick * bulge) + raised, skin(1, 0 * bulge - 0.05) + raised
    side = [f for i in range(rim) for k in [(i + 1) % rim] for f in ((i, n + i, k), (k, n + i, n + k))]
    model.solid("claw", material, np.vstack([front, back]), np.vstack([faces, faces[:, ::-1] + n, side]))


claw("stone_mid", [(458, 118), (415, 116), (365, 150), (318, 215), (345, 250), (405, 272), (432, 245), (432, 190)],
     (450, 118), over=True)
claw("stone_mid", [(300, 200), (255, 215), (210, 280), (180, 408), (240, 398), (300, 372), (345, 335), (395, 300),
                   (388, 288), (345, 304), (300, 330), (286, 300), (302, 255)], (295, 205), over=True)
claw("stone_dark", [(256, 418), (215, 465), (182, 535), (178, 610), (184, 665), (174, 710), (205, 705), (255, 650),
                    (295, 580), (315, 538), (285, 532), (262, 510), (256, 465)], (250, 420))
claw("stone_dark", [(438, 530), (415, 550), (388, 620), (372, 690), (382, 750), (376, 805), (402, 826), (436, 800),
                    (468, 725), (478, 660), (446, 632), (434, 590)], (435, 532))
claw("stone_mid", [(728, 470), (712, 495), (705, 560), (690, 600), (645, 622), (655, 670), (690, 720), (715, 772),
                   (760, 778), (770, 700), (772, 590), (758, 510)], (728, 472))
claw("stone_mid", [(818, 332), (808, 345), (822, 400), (808, 458), (754, 474), (790, 520), (850, 562), (905, 590),
                   (922, 560), (910, 480), (890, 400), (855, 350)], (756, 476))
claw("stone_dark", [(762, 162), (765, 200), (795, 238), (758, 242), (762, 258), (792, 280), (770, 318), (830, 322),
                    (895, 322), (890, 270), (858, 205), (815, 165)], (764, 164), over=True)
claw("stone_mid", [(690, 100), (655, 125), (650, 160), (672, 200), (652, 262), (690, 288), (728, 262), (750, 210),
                   (722, 175), (715, 120)], (690, 104), over=True)


def back_claw(bearing, height, width, lean, material):
    """An invented claw on the hidden side, `bearing` degrees round from the right."""
    a = np.radians(bearing)
    path, girth = [], []
    for t in np.linspace(0, 1, 12):
        polar = np.pi / 2 - t * height
        a_t = a + lean * t * t
        path.append(middle + MOUND * (1.05 + 0.08 * t**3) * [np.sin(polar) * np.cos(a_t), np.cos(polar),
                                                             np.sin(polar) * np.sin(a_t)])
        girth.append(width * (1 - t) ** 0.7 * (1 + 0.5 * np.sin(np.pi * min(t * 1.6, 1))) + 0.004)
    path = np.array(path)
    model.tube("claw", material, path, girth, 12, flatten=(path - middle) / MOUND**2)


back_claw(-90, 0.70, 0.105, -0.2, "stone_mid")

# --- pebbles set in the mound and lying round it ----------------------------------------------
for x, y, wide, high in ((308, 440, 27, 24), (353, 540, 21, 18), (320, 602, 18, 15), (358, 586, 11, 6), (331, 655, 21, 12),
                         (334, 698, 20, 15), (503, 589, 29, 28), (580, 588, 28, 27), (613, 537, 29, 25), (682, 509, 17, 28),
                         (771, 417, 23, 23), (765, 352, 22, 13), (725, 312, 32, 22), (616, 218, 29, 17), (597, 171, 21, 11),
                         (498, 232, 22, 15), (471, 188, 15, 9), (503, 400, 17, 12), (562, 452, 12, 10)):
    point, away = on_mound(x, y)
    wide, high = wide / 512, high / 512
    model.ellipsoid("mound_pebble", "stone_light" if wide > 0.045 else "stone_mid", point,
                    (wide, max(high, 0.02), wide * 0.9), 8)
for i, (x, y, wide, deep) in enumerate((
        (275, 710, 26, 22), (137, 690, 16, 18), (118, 538, 8, 8), (135, 492, 13, 9), (960, 414, 17, 16), (952, 500, 10, 18),
        (893, 645, 18, 17), (849, 712, 16, 18), (656, 838, 30, 14), (497, 876, 28, 15))):
    wide, deep = wide / 512, deep / 512
    model.boulder("pebble", "stone_light", at(x, y + 8), (wide, 0.75 * min(wide, deep) + 0.01, deep), seed=20 + i)
for start, end in (((192, 758), (248, 810)), ((288, 768), (330, 800))):  # two long chips
    model.tube("pebble", "stone_light", np.linspace(at(*start, 0.02), at(*end, 0.02), 5),
               [0.012, 0.03, 0.036, 0.03, 0.008], 6, smooth=False)

# --- sharpened stakes ---------------------------------------------------------------------------


def stake(foot, tip, width, split=(0.3, 0, 1)):
    """A split log: bark behind, orange wood in front, pointed at the tip."""
    foot, tip = np.asarray(foot), np.asarray(tip)
    way = unit(tip - foot)
    face = unit(np.asarray(split, float) - way * (way @ np.asarray(split, float)))
    t = np.array([0, 0.03, 0.3, 0.6, 0.85, 1])
    girth = width * np.array([0.75, 0.95, 1, 0.8, 0.42, 0.04])
    line = foot + (tip - foot) * t[:, None]
    model.tube("stake_bark", "bark", line, girth, 9, smooth=False)
    model.tube("stake_wood", "wood", line[:-1] + face * girth[:-1, None] * 0.42, girth[:-1] * 0.80, 9)
    model.tube("stake_core", "wood_light", line[1:-1] + face * girth[1:-1, None] * 1.02, girth[1:-1] * 0.28, 6)


stake(at(163, 482), at(84, 256, 0.70), 0.040)
stake(at(914, 368), at(984, 166, 0.66), 0.052, (-0.4, 0, 1))
stake(at(592, 832), at(648, 706, 0.42), 0.034)
point, away = on_mound(550, 312)
stake(point - away * 0.02, at(538, 180, point[1] + 0.30), 0.040)

# --- the gun lying in the top --------------------------------------------------------------------
# A plank behind it, a lumpy team-coloured barrel and a white muzzle pointing down to the right.
plank = [on_mound(x, y) for x, y in ((436, 222), (480, 262), (530, 305), (585, 345), (630, 378), (664, 412))]
line = np.array([p + n * 0.035 for p, n in plank])
model.tube("plank", "bark", line, [0.012, 0.034, 0.04, 0.04, 0.034, 0.008], 8, flatten=UP)
model.tube("plank_wood", "wood", line + [0, 0.018, 0.018], [0.006, 0.024, 0.03, 0.03, 0.026, 0.004], 8, flatten=UP)
barrel = spline([on_mound(x, y)[0] + on_mound(x, y)[1] * 0.055 for x, y in ((441, 268), (470, 318), (520, 352),
                                                                            (565, 392), (585, 408))],
                8, closed=False)
where = np.linspace(0, 1, len(barrel))
girth = np.interp(where, [0, 0.06, 0.3, 0.5, 0.68, 0.85, 1], [0.012, 0.05, 0.085, 0.088, 0.062, 0.078, 0.07])
model.tube("gun_barrel", "team", barrel, girth, 18)
aim = unit(barrel[-1] - barrel[-4])
muzzle = barrel[-1]
model.tube("gun_muzzle", "white", muzzle + aim * np.array([[-0.01], [0], [0.055], [0.06]]), [0.03, 0.066, 0.062, 0.03], 18)
ring = muzzle + aim * np.array([[0.05], [0.055], [0.095], [0.10], [0.10], [0.07]])
model.tube("gun_collar", "stone_light", ring, [0.03, 0.066, 0.064, 0.055, 0.036, 0.034], 18)
model.tube("gun_bore", "bark", muzzle + aim * np.array([[0.09], [0.102]]), 0.037, 14)
for x, y in ((503, 300), (505, 402)):  # stones wedging the barrel
    point, away = on_mound(x, y)
    model.ellipsoid("gun_wedge", "stone_mid", point + away * 0.02, (0.045, 0.035, 0.035), 8)

model.save(HERE / "defencetower0b0.glb")
