#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Racetrack level 3 (racetrack2b0), modelled by hand from its HD sprite.

`at(x, y, height)` takes a pixel of the 768 px HD sprite enlarged to 1536 px, and a
height in map tiles, so a part moves by pointing at a new place in the art. Marks on a
surface are only pixels: `on(x, y)` finds the surface shown there. The slope of the
raised tube is a guess, and the backs of the buildings are invented. README.md beside
this file has the steps.

    python content-src/gfx/authored/buildings/racetrack2b0.py    # rewrites racetrack2b0.glb
"""

import sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[3] / "tools/artwork"))
from building_mesh import Model, SpriteView, ring_faces, spline, unit  # noqa: E402

at = SpriteView(1536, tiles=6)
model = Model(
    "racetrack_level_3",
    {
        "steel_white": ((206, 206, 209), 0.35),
        "steel_light": ((178, 178, 181), 0.4),
        "steel": ((132, 132, 134), 0.45),
        "steel_dark": ((82, 82, 85), 0.5),
        "black": ((20, 20, 22), 0.8),
        "copper": ((138, 98, 74), 0.5),
        "copper_light": ((196, 156, 124), 0.5),
        "team": ((70, 235, 80), 0.25),
    },
)
UP = np.array([0.0, 1, 0])
VIEW = np.array([0, at.sin, at.cos])  # toward the viewer
FULL = np.linspace(0, 2 * np.pi, 40, endpoint=False)


# --- helpers ---------------------------------------------------------------------------------
def trace(points, steps=5):
    return spline([at(*p) for p in points], steps, closed=False)


def spread(values, count):
    """A list of radii spread evenly along a path of `count` points."""
    return np.interp(np.linspace(0, 1, count), np.linspace(0, 1, len(values)), values)


def pipe(name, material, points, radius, sides=8, steps=5):
    """A bar through points (x, y, height) of the art."""
    line = trace(points, steps)
    model.tube(name, material, line, spread(np.atleast_1d(radius), len(line)), sides)
    return line


def oval(centre, rx, rz, angle, height=0.0):
    """Points round an oval; angle 0 is right, pi / 2 the front."""
    angle = np.asarray(angle, float)
    height = np.broadcast_to(np.asarray(height, float), angle.shape)
    return np.stack([rx * np.cos(angle), height, rz * np.sin(angle)], -1) + centre


def drum(name, material, centre, profile, squash=1.0, lean=0.0):
    """A (radius, height) profile turned about `centre`, `squash` times as deep as wide,
    its axis leaning sideways by `lean` per unit of height."""
    rings = [oval(centre + [lean * y, 0, 0], r, r * squash, FULL, y) for r, y in profile]
    model.solid(name, material, np.concatenate(rings), ring_faces(len(rings), len(FULL)))


def hoop(name, material, centre, rx, rz, height, radius, sides=7):
    model.tube(name, material, oval(centre, rx, rz, FULL, height), radius, sides, closed=True)


def collar(name, material, line, share, radius, half=0.03):
    """A band round a pipe, `share` of the way along it."""
    i = int(np.clip(share * (len(line) - 1), 1, len(line) - 2))
    along = unit(line[i + 1] - line[i - 1])
    model.tube(name, material, [line[i] - along * half, line[i], line[i] + along * half], radius, 14)


def box(name, material, centre, half, low, high, turn=0.0, taper=1.0):
    c, s = np.cos(turn), np.sin(turn)
    model.loft(
        name,
        material,
        *(
            [
                centre + [(x * c - z * s) * k, y, (x * s + z * c) * k]
                for x, z in ((half[0], half[1]), (half[0], -half[1]), (-half[0], -half[1]), (-half[0], half[1]))
            ]
            for y, k in ((low, 1.0), (high, taper))
        ),
    )


def on(pixels, triangles):
    """The visible surface at each pixel of the art, and its normal (NaN: nothing there)."""
    rows = np.array([[1.0, 0, 0], np.cross(VIEW, [1.0, 0, 0]), VIEW])
    a, b, c = np.moveaxis(triangles @ rows.T, 1, 0)
    normals = unit(np.cross(triangles[:, 1] - triangles[:, 0], triangles[:, 2] - triangles[:, 0]))
    area = (b[:, 0] - a[:, 0]) * (c[:, 1] - a[:, 1]) - (c[:, 0] - a[:, 0]) * (b[:, 1] - a[:, 1])
    ok = np.abs(area) > 1e-10
    a, b, c, area, normals = a[ok], b[ok], c[ok], area[ok], normals[ok]
    places, facing = np.full((len(pixels), 3), np.nan), np.full((len(pixels), 3), np.nan)
    for i, p in enumerate(np.array([at(x, y) for x, y in pixels]) @ rows.T):
        x, y = p[0] - a[:, 0], p[1] - a[:, 1]
        v = (x * (c[:, 1] - a[:, 1]) - (c[:, 0] - a[:, 0]) * y) / area
        w = ((b[:, 0] - a[:, 0]) * y - x * (b[:, 1] - a[:, 1])) / area
        inside = np.flatnonzero((v >= 0) & (w >= 0) & (v + w <= 1))
        if len(inside):
            depth = (a[:, 2] * (1 - v - w) + b[:, 2] * v + c[:, 2] * w)[inside]
            k = np.argmax(depth)
            places[i], facing[i] = np.array([p[0], p[1], depth[k]]) @ rows, normals[inside[k]]
    return places, facing


def part(name):
    """The triangles of a part modelled so far."""
    return np.concatenate([t for (n, _), pieces in model.parts.items() for t, _ in pieces if n == name])


def mark(name, material, pixels, radius, target, steps=5, sides=6, lift=0.0):
    """A flattened bar lying on part `target` along a line of pixels."""
    places, facing = on(spline(pixels, steps, closed=False), part(target))
    good = np.isfinite(places[:, 0])
    line = places[good] + facing[good] * lift
    model.tube(name, material, line, spread(np.atleast_1d(radius), len(line)), sides, flatten=facing[good])


def patch(name, material, outline, target, lift=0.012, smooth=True):
    """A thin plate lying on part `target`, its outline given in pixels."""
    edge = (
        spline(outline, 5)
        if smooth
        else np.concatenate(
            [
                np.linspace(a, b, 5, endpoint=False)
                for a, b in zip(np.array(outline, float), np.roll(np.array(outline, float), -1, 0))
            ]
        )
    )
    middle, surface = edge.mean(0), part(target)
    for _ in range(20):  # draw in what hangs over the part's edge
        off = ~np.isfinite(on(edge, surface)[0][:, 0])
        edge[off] += (middle - edge[off]) * 0.05
    rings = [middle + (edge - middle) * s for s in (1, 1, 0.66, 0.33)] + [np.tile(middle, (len(edge), 1))]
    vertices = []
    for i, ring in enumerate(rings):
        places, facing = on(ring, surface)
        vertices.append(places + facing * (lift if i else -0.02))
    faces = np.array(ring_faces(len(rings), len(edge)))
    a, b, c = np.moveaxis(np.concatenate(vertices)[faces], 1, 0)
    if (np.cross(b - a, c - a) @ VIEW).sum() < 0:
        faces = faces[:, ::-1]
    model.add(name, material, np.concatenate(vertices), faces)


# --- the lamp tower: a steel gourd with a dish, an eye and a head on a stalk -----------------
gourd = at(1137, 652)
LEAN = -0.046
drum(
    "gourd",
    "steel_light",
    gourd,
    [
        (0, 0),
        (0.44, 0),
        (0.52, 0.10),
        (0.56, 0.26),
        (0.56, 0.38),
        (0.53, 0.56),
        (0.46, 0.77),
        (0.375, 0.98),
        (0.30, 1.20),
        (0.245, 1.42),
        (0.22, 1.65),
        (0.205, 1.95),
        (0.20, 2.30),
        (0, 2.30),
    ],
    lean=LEAN,
)
hoop("gourd_foot", "steel_dark", gourd, 0.47, 0.47, 0.04, 0.05)
dish = gourd + [LEAN * 2.5, 0, 0]
DISH = 2.56
drum(
    "dish",
    "steel",
    dish,
    [
        (0, 2.22),
        (0.20, 2.22),
        (0.30, 2.40),
        (0.425, DISH - 0.05),
        (0.43, DISH),
        (0.40, DISH + 0.015),
        (0.20, DISH - 0.02),
        (0, DISH - 0.02),
    ],
    0.90,
)
hoop("dish_rim", "steel_white", dish, 0.43, 0.387, DISH - 0.01, 0.024)
for a in np.linspace(0, 2 * np.pi, 16, endpoint=False):
    model.ellipsoid("dish_bolt", "steel_dark", oval(dish, 0.445, 0.40, a, DISH - 0.04), 0.022, 4)
model.ellipsoid("eye", "copper", at(1114, 319, DISH + 0.02), (0.18, 0.12, 0.16), 12)
for x in (1096, 1132):
    model.ellipsoid("eye_glass", "team", at(x, 317, DISH + 0.075), (0.056, 0.075, 0.085), 8)
for straps, thick in (
    (((1082, 412), (1074, 455), (1060, 510), (1032, 575), (1010, 640)), [0.045, 0.05, 0.06, 0.055, 0.05]),
    (((1148, 412), (1158, 455), (1182, 515), (1222, 580), (1246, 650)), [0.05, 0.055, 0.065, 0.06, 0.06]),
):
    mark("strap", "copper", straps, thick, "gourd", sides=8)
mark("gourd_band", "steel_dark", [(1062, 512), (1112, 522), (1172, 512)], 0.035, "gourd")
patch(
    "gourd_window", "black", [(1080, 560), (1158, 560), (1175, 606), (1120, 616), (1064, 606)], "gourd", smooth=False
)
patch("gourd_door", "copper", [(1050, 648), (1078, 680), (1080, 735), (1030, 715), (1018, 680)], "gourd")
mark("gourd_seam", "steel", [(1108, 440), (1110, 500)], 0.02, "gourd")
patch(
    "valve",
    "steel_dark",
    [(1155, 648), (1185, 668), (1182, 704), (1152, 714), (1124, 694), (1126, 662)],
    "gourd",
    0.03,
)
for spoke in (((1132, 664), (1178, 700)), ((1176, 660), (1134, 700)), ((1154, 652), (1154, 710))):
    mark("valve", "steel_white", spoke, 0.016, "valve", lift=0.005)
pipe(
    "stalk",
    "steel",
    [(1080, 262, 2.52), (1078, 215, 2.90), (1076, 170, 3.25), (1072, 140, 3.46)],
    [0.10, 0.08, 0.075, 0.085],
    14,
)
for h, y in ((2.75, 232), (3.05, 194)):
    model.ellipsoid("stalk", "steel_dark", at(1078, y, h), (0.10, 0.03, 0.10), 8)
head = at(1066, 118, 0) + [0, 0, 3.52 * at.cos / at.sin]
drum(
    "head", "steel_dark", head, [(0, 3.40), (0.15, 3.40), (0.235, 3.47), (0.235, 3.58), (0.17, 3.62), (0, 3.62)], 0.62
)
drum("head_glass", "steel_light", head, [(0, 3.60), (0.165, 3.60), (0.15, 3.65), (0, 3.67)], 0.62)
for side in (-1, 1):
    model.ellipsoid("head_ear", "steel_dark", head + [side * 0.22, 3.54, 0], (0.04, 0.10, 0.08), 6)

# --- the raised tube: from the head, sweeping down the left to the infield -------------------
SLIDE = [
    (1052, 50, 3.80),
    (1010, 48, 3.72),
    (950, 72, 3.55),
    (865, 120, 3.25),
    (800, 168, 3.00),
    (735, 224, 2.72),
    (690, 288, 2.45),
    (645, 345, 2.25),
    (588, 394, 2.05),
    (514, 437, 1.85),
    (424, 466, 1.65),
    (350, 494, 1.45),
    (300, 532, 1.25),
    (288, 578, 1.05),
    (308, 630, 0.85),
    (350, 678, 0.68),
    (412, 720, 0.50),
    (485, 762, 0.33),
    (560, 792, 0.20),
    (618, 798, 0.15),
]
slide = pipe("slide", "steel_white", SLIDE, [0.10, 0.105, 0.105, 0.11, 0.11], 14)
for share in (0.09, 0.17, 0.25, 0.36, 0.45, 0.55, 0.66, 0.74, 0.83, 0.92):
    collar("slide_band", "steel_dark", slide, share, 0.114, 0.012)
pipe(
    "slide_mouth",
    "black",
    [(1052, 50, 3.80), (1062, 60, 3.80), (1072, 78, 3.74), (1070, 100, 3.62)],
    [0.095, 0.10, 0.09, 0.07],
    12,
)
collar("slide_end", "steel_dark", slide, 1.0, 0.122, 0.05)
model.tube(
    "slide_end", "black", [slide[-1], slide[-1] + [0.05, 0, 0], slide[-1] + [0.07, 0, 0]], [0.112, 0.112, 0.10], 14
)
pipe(
    "slide_brace",
    "steel_dark",
    [(872, 126, 3.12), (820, 182, 2.82), (770, 220, 2.62), (716, 262, 2.46)],
    [0.05, 0.035, 0.035, 0.06],
    8,
)
pipe("slide_hook", "steel_dark", [(690, 300, 2.40), (700, 320, 2.25), (716, 344, 2.08)], [0.05, 0.04, 0.01], 6)
# its copper mast
mast = at(855, 562)
box("mast", "copper_light", mast, (0.125, 0.10), 0, 0.26)
box("mast", "copper", mast, (0.105, 0.085), 0.26, 0.30)
model.tube("mast", "copper_light", [mast + [0, 0.25, 0], mast + [0, 1.2, 0]], [0.062, 0.05], 10)
box("mast", "copper", mast + [-0.03, 0, 0], (0.07, 0.06), 0.95, 1.25)
model.tube("mast", "copper_light", [mast + [0, 1.2, 0], mast + [0, 2.0, 0]], [0.05, 0.05], 10)
box("mast", "copper_light", mast + [-0.01, 0, 0], (0.075, 0.065), 1.80, 2.18)
model.tube(
    "mast", "copper_light", [mast + [0, 2.1, 0], mast + [0.0, 2.7, -0.03], at(852, 140, 3.18)], [0.034, 0.03, 0.03], 8
)

# --- the coil: a tube from the dish winding down round a column ------------------------------
column = at(725, 742)
drum(
    "column",
    "steel_dark",
    column,
    [(0, 0), (0.27, 0), (0.27, 0.07), (0.22, 0.12), (0.17, 0.16), (0.16, 2.3), (0, 2.3)],
)
for i, h in enumerate((0.35, 0.55, 0.75, 0.95)):
    model.ellipsoid("column_gear", "steel", column + [0.06 * (-1) ** i, h, 0.12], (0.10, 0.09, 0.08), 7, smooth=False)
COIL = 0.28  # radius of the winding
turns = np.radians(np.arange(255, -541, -15))
wound = oval(
    column,
    COIL,
    COIL * 1.05,
    turns,
    np.interp(turns, np.radians([-540, -450, -270, -90, 90, 255]), [0.98, 1.28, 1.66, 1.94, 2.20, 2.44]),
)
lower = [at(*p) for p in ((648, 655, 0.74), (664, 706, 0.56), (700, 745, 0.40), (752, 768, 0.24))]
coil = np.vstack([[at(812, 372, 2.52), at(778, 376, 2.50)], wound, spline(lower, 6, closed=False)])
model.tube("coil", "steel_white", coil, 0.125, 14)
for share in (0.14, 0.25, 0.34, 0.42, 0.51, 0.60, 0.72, 0.86):
    collar("coil_band", "steel_dark", coil, share, 0.131, 0.012)
model.tube(
    "coil_end",
    "black",
    [coil[-1], coil[-1] + [0.08, -0.02, 0.01], coil[-1] + [0.12, -0.03, 0.02]],
    [0.13, 0.13, 0.11],
    14,
)
pipe("bridge", "steel_white", [(1042, 300, 2.56), (980, 306, 2.55), (912, 322, 2.53)], 0.108, 14)
pipe("bridge", "black", [(915, 321, 2.53), (850, 344, 2.53), (775, 372, 2.51)], [0.10, 0.09, 0.08], 12)
pipe("bridge", "steel_white", [(918, 344, 2.48), (850, 366, 2.47), (775, 390, 2.46)], 0.042, 8)
cap = at(728, 424, 0) + [0, 0, 2.42 * at.cos / at.sin]
drum("cap", "copper", cap, [(0, 2.25), (0.17, 2.25), (0.195, 2.36), (0.20, 2.42), (0.19, 2.44), (0, 2.44)])
for a in np.radians([30, 150, 270]):  # three panes under copper ribs
    lift = np.linspace(0, np.pi / 2, 7)
    around = np.linspace(a - np.radians(52), a + np.radians(52), 9)
    grid = np.concatenate(
        [oval(cap, 0.185 * np.cos(t), 0.185 * np.cos(t), around, 2.43 + 0.12 * np.sin(t)) for t in lift]
    )
    faces = [f for f in ring_faces(7, 9) if max(f) - min(f) <= 10]
    faces = [f for f in faces if not {v % 9 for v in f} >= {0, 8}]
    model.add("cap_glass", "team", grid, faces)
for a in np.radians([90, 210, 330]):
    t = np.linspace(0, np.pi / 2, 7)
    model.tube(
        "cap_rib",
        "copper",
        np.stack([0.19 * np.cos(t) * np.cos(a), 2.43 + 0.125 * np.sin(t), 0.19 * np.cos(t) * np.sin(a)], 1) + cap,
        0.022,
        6,
    )

# --- the ground track: dark pipe all the way round -------------------------------------------
PIPE = 0.13  # height of its middle
back = pipe(
    "track",
    "steel_dark",
    [
        (1010, 580, PIPE),
        (930, 566, PIPE),
        (850, 560, PIPE),
        (740, 562, PIPE),
        (620, 566, PIPE),
        (520, 584, PIPE),
        (440, 622, PIPE),
        (370, 672, PIPE),
        (300, 722, PIPE),
        (240, 770, PIPE),
    ],
    [0.13, 0.12, 0.11, 0.11, 0.10, 0.12, 0.125],
    12,
)
for share in (0.64, 0.76, 0.88):
    collar("track_collar", "steel", back, share, 0.14, 0.02)
left = pipe(
    "track",
    "steel_dark",
    [(165, 870, PIPE), (152, 940, PIPE), (150, 1000, PIPE), (160, 1080, PIPE), (182, 1160, PIPE), (205, 1230, PIPE)],
    [0.09, 0.105, 0.115, 0.12, 0.115],
    12,
)
collar("track_collar", "steel_white", left, 0.36, 0.135, 0.035)
collar("track_collar", "steel", left, 0.62, 0.128, 0.02)
front = pipe(
    "track",
    "steel_dark",
    [
        (430, 1392, PIPE),
        (500, 1412, PIPE),
        (580, 1427, PIPE + 0.03),
        (720, 1437, PIPE + 0.04),
        (890, 1440, PIPE + 0.03),
        (980, 1420, PIPE),
        (1070, 1384, PIPE),
        (1160, 1338, PIPE),
    ],
    [0.14, 0.15, 0.165, 0.17, 0.155, 0.115, 0.105, 0.11],
    14,
)
for share, size in ((0.14, 0.165), (0.27, 0.175), (0.63, 0.172)):
    collar("track_collar", "steel_light", front, share, size + 0.008, 0.03)
for x, y in ((730, 1402), (765, 1408), (790, 1402)):
    model.ellipsoid("track_valve", "steel_light", at(x, y, 0.30), (0.035, 0.05, 0.035), 6, smooth=False)
pipe("track_valve", "steel_light", [(716, 1455, 0.18), (716, 1478, 0.13), (716, 1496, 0.03)], [0.10, 0.085, 0.05], 8)
for x in (655, 795, 852):
    model.ellipsoid("track_valve", "steel_light", at(x, 1455, 0.24), (0.07 if x == 655 else 0.022, 0.022, 0.03), 6)
right = pipe(
    "track",
    "steel_dark",
    [
        (1215, 668, 0.18),
        (1270, 712, PIPE),
        (1320, 765, PIPE),
        (1362, 830, PIPE),
        (1384, 900, PIPE),
        (1386, 985, PIPE),
        (1372, 1070, PIPE),
        (1348, 1150, PIPE),
        (1330, 1200, PIPE),
    ],
    [0.15, 0.13, 0.10, 0.095, 0.095, 0.095, 0.095, 0.09],
    12,
)
collar("track_collar", "steel", right, 0.25, 0.145, 0.03)
collar("track_collar", "steel_white", right, 0.48, 0.125, 0.04)
collar("track_collar", "steel", right, 0.70, 0.108, 0.02)
for x0, y0, x1, y1 in (
    (1308, 742, 1340, 790),
    (1376, 905, 1380, 960),
    (1384, 1010, 1378, 1060),
    (1364, 1090, 1352, 1130),
    (935, 1424, 985, 1408),
    (150, 1010, 160, 1065),
    (178, 1130, 188, 1170),
):  # gleams along the top
    pipe(
        "track_gleam",
        "steel_light",
        [(x0, y0, PIPE + 0.075), ((x0 + x1) / 2, (y0 + y1) / 2, PIPE + 0.078), (x1, y1, PIPE + 0.075)],
        0.03,
        6,
    )
# the crook: a fat pipe arching over the back track, carrying the slide's bracket
crook = pipe(
    "crook",
    "steel_light",
    [
        (402, 596, 0.16),
        (412, 556, 0.42),
        (450, 524, 0.68),
        (500, 524, 0.76),
        (536, 560, 0.60),
        (546, 610, 0.34),
        (544, 652, 0.10),
    ],
    [0.13, 0.15, 0.16, 0.165, 0.165, 0.165, 0.16],
    14,
)
collar("crook_band", "steel_dark", crook, 0.05, 0.155, 0.03)
collar("crook_band", "steel_dark", crook, 0.95, 0.172, 0.02)
pipe("bracket", "steel_dark", [(516, 505, 0.88), (532, 472, 1.25), (552, 420, 1.80)], [0.09, 0.055, 0.05], 8)

# --- the pod at the left on its spidery frame ------------------------------------------------
pod = at(202, 860)
POD = 0.30  # height of its rim
drum(
    "pod",
    "steel_dark",
    pod,
    [(0, 0.04), (0.24, 0.04), (0.34, 0.14), (0.425, POD - 0.03), (0.425, POD), (0.36, POD + 0.01), (0, POD)],
    0.78,
)
hoop("pod_rim", "steel", pod, 0.415, 0.325, POD, 0.028)
drum(
    "pod_glass",
    "team",
    pod,
    [(0, POD - 0.01), (0.36, POD - 0.01), (0.33, POD + 0.035), (0.18, POD + 0.06), (0, POD + 0.065)],
    0.74,
)
for bar in (
    ((112, 792), (150, 800), (185, 796)),
    ((238, 790), (262, 796), (285, 800)),
    ((160, 868), (158, 848), (140, 838)),
    ((216, 872), (214, 850), (238, 842)),
    ((183, 772), (188, 786), (178, 796)),
    ((236, 768), (232, 786), (244, 796)),
):
    mark("pod_bar", "steel_dark", bar, [0.03, 0.045, 0.02], "pod_glass")
for path in (
    (
        (60, 872, 0.12),
        (55, 800, 0.40),
        (52, 735, 0.72),
        (68, 690, 0.95),
        (95, 673, 1.02),
        (180, 672, 1.0),
        (270, 684, 0.92),
        (322, 706, 0.80),
        (328, 760, 0.45),
    ),
    ((52, 735, 0.72), (88, 712, 0.70), (98, 750, 0.42), (112, 770, 0.33)),
    ((300, 745, 0.55), (306, 790, 0.38), (302, 850, 0.22), (300, 884, 0.05)),
):
    pipe("pod_frame", "steel_dark", path, 0.024, 7)
for path in (
    ((110, 862, 0.22), (76, 872, 0.12), (40, 878, 0.03)),
    ((120, 890, 0.18), (100, 908, 0.1), (84, 928, 0.02)),
    ((262, 895, 0.18), (284, 920, 0.1), (300, 948, 0.02)),
    ((285, 870, 0.2), (312, 882, 0.1), (324, 892, 0.02)),
    ((300, 806, 0.24), (330, 790, 0.18), (360, 776, 0.12)),
):
    pipe("pod_leg", "steel_dark", path, [0.045, 0.034, 0.03], 7)
    model.ellipsoid("pod_foot", "steel", at(*path[-1]) + UP * 0.02, (0.045, 0.035, 0.04), 6)
pipe(
    "pod_leg",
    "steel_dark",
    [(222, 905, 0.16), (210, 950, 0.12), (206, 1010, 0.08), (200, 1055, 0.03)],
    [0.045, 0.03, 0.028],
    7,
)
for x, y in ((98, 776), (300, 768), (302, 826), (100, 852)):
    model.ellipsoid("pod_joint", "steel", at(x, y, 0.28), 0.05, 6)

# --- the workshop ----------------------------------------------------------------------------
shop = at(332, 1332)
LID = 1.82  # height of its lid
drum(
    "shop",
    "steel_light",
    shop,
    [
        (0, 0),
        (0.50, 0),
        (0.555, 0.06),
        (0.57, 0.20),
        (0.575, 1.3),
        (0.585, LID - 0.12),
        (0.56, LID - 0.06),
        (0, LID - 0.06),
    ],
    0.94,
)
lid = shop + [0.08, 0, 0]
drum(
    "shop_lid",
    "steel",
    lid,
    [
        (0, LID - 0.1),
        (0.585, LID - 0.1),
        (0.60, LID - 0.03),
        (0.585, LID + 0.01),
        (0.53, LID + 0.02),
        (0, LID + 0.03),
    ],
    0.86,
)
hoop("shop_lid_rim", "steel_dark", lid, 0.595, 0.512, LID - 0.03, 0.028)
for a, b, half in (((320, 1190), (428, 1022), 0.045), ((372, 1196), (462, 1046), 0.02)):
    mark("shop_gleam", "steel_light", [a, ((a[0] + b[0]) / 2, (a[1] + b[1]) / 2), b], half, "shop_lid")
patch("shop_hatch", "copper", [(303, 1070), (356, 1110), (304, 1152), (252, 1110)], "shop_lid", 0.03, smooth=False)
# its front: ribs, a lamp in a square frame, vents, a pilaster with holes
mark(
    "shop_rib",
    "steel_white",
    [(303, 1212), (300, 1290), (298, 1360), (296, 1434)],
    [0.085, 0.09, 0.09, 0.075],
    "shop",
    sides=10,
)
mark("shop_rib", "steel_light", [(428, 1360), (424, 1395), (412, 1432)], 0.05, "shop", sides=8)
for row in (
    ((205, 1220), (240, 1238), (276, 1244)),
    ((208, 1335), (240, 1356), (274, 1362)),
    ((214, 1376), (242, 1396), (272, 1402)),
    ((328, 1250), (375, 1250), (414, 1246)),
    ((330, 1362), (375, 1362), (414, 1356)),
):
    mark("shop_panel", "steel_dark", row, 0.026, "shop")
face = unit(np.array([0.26, 0.10, 1.0]))  # the way the lamp's frame faces
right_of = unit(np.cross(UP, face))
above = np.cross(face, right_of)
lamp = on([(388, 1303)], part("shop"))[0][0] + face * 0.05
for name, material, half, near, far in (
    ("shop_frame", "steel_dark", 0.235, -0.15, -0.012),
    ("shop_frame", "steel", 0.195, -0.12, 0.0),
):
    model.loft(
        name,
        material,
        *(
            [lamp + (right_of * x + above * y) * half + face * d for x, y in ((1, 1), (1, -1), (-1, -1), (-1, 1))]
            for d in (near, far)
        ),
    )
circle = np.cos(FULL)[:, None] * right_of + np.sin(FULL)[:, None] * above
model.tube("lamp_ring", "copper", lamp + circle * 0.155 + face * 0.01, 0.034, 8, closed=True)
rings = [lamp + circle * 0.15 * np.cos(t) + face * 0.075 * np.sin(t) for t in np.linspace(0, np.pi / 2, 6)]
model.solid(
    "lamp", "team", np.concatenate([np.tile(lamp - face * 0.02, (len(FULL), 1)), *rings]), ring_faces(7, len(FULL))
)
diamond = [lamp + (right_of * x + above * y) * 0.065 + face * 0.072 for x, y in ((0, 1), (1, 0), (0, -1), (-1, 0))]
for i in range(4):
    model.tube("lamp_bar", "copper", [diamond[i], diamond[(i + 1) % 4]], 0.014, 6)
    outer = (diamond[i] - lamp - face * 0.072) * 2.3
    model.tube(
        "lamp_bar", "copper", [diamond[i], lamp + outer * 0.7 + face * 0.05, lamp + outer + face * 0.01], 0.014, 6
    )
patch("shop_vent", "black", [(312, 1382), (412, 1378), (406, 1416), (318, 1420)], "shop", smooth=False)
for x in range(326, 406, 15):
    mark("shop_vent", "steel_light", [(x, 1384), (x + 1, 1414)], 0.012, "shop", lift=0.018)
model.ellipsoid("side_lamp", "team", at(182, 1290, 0.40), (0.095, 0.17, 0.12), 12)
model.tube(
    "side_lamp_ring",
    "copper",
    at(196, 1290, 0.40) + np.stack([0 * FULL, 0.17 * np.cos(FULL), 0.13 * np.sin(FULL)], 1),
    0.028,
    7,
    closed=True,
)
buttress = at(472, 1330)
box("shop_pilaster", "steel_light", buttress, (0.10, 0.20), 0, 1.45, 0.45, 0.94)
for y in (1222, 1258, 1294, 1332, 1370):
    patch(
        "shop_hole", "black", [(461, y - 9), (475, y - 9), (475, y + 9), (461, y + 9)], "shop_pilaster", smooth=False
    )
# the copper rack on its right side
rack = [at(518, 1360), at(556, 1340)]
for foot in rack:
    model.tube("rack", "copper", [foot, foot + UP * 0.9, foot + UP * 1.78], [0.045, 0.038, 0.04], 8)
rear = rack[1] + [-0.02, 0, -0.30]
model.tube("rack", "copper", [rear, rear + UP * 1.70], 0.035, 8)
for h in np.arange(0.2, 1.75, 0.22):
    model.tube("rack", "copper_light", [rack[0] + UP * h, rack[1] + UP * (h - 0.03)], 0.03, 7)
    model.tube("rack", "copper", [rack[1] + UP * (h - 0.03), rear + UP * h], 0.022, 6)
model.ellipsoid("rack_cap", "copper_light", at(534, 1088, 1.85), (0.12, 0.07, 0.09), 8)
pipe("rack_foot", "copper", [(540, 1345, 0.12), (552, 1368, 0.06), (566, 1388, 0.02)], [0.05, 0.04, 0.02], 7)
# the crane on its lid
model.lathe(
    "crane", "copper", at(341, 1008, LID + 0.03), [(0, 0), (0.075, 0), (0.07, 0.05), (0.03, 0.08), (0, 0.08)], 16
)
pipe(
    "crane",
    "copper",
    [(341, 1008, LID + 0.05), (341, 960, LID + 0.42), (344, 925, LID + 0.70), (352, 908, LID + 0.80)],
    0.036,
    8,
)
pipe("crane", "copper", [(352, 908, LID + 0.80), (420, 942, LID + 0.72), (482, 974, LID + 0.62)], 0.036, 8)
pipe(
    "crane",
    "copper",
    [(482, 974, LID + 0.62), (489, 1020, LID + 0.32), (486, 1086, LID - 0.12)],
    [0.04, 0.05, 0.06],
    8,
)
model.ellipsoid("shop_tap", "steel_dark", at(494, 1132, 1.62), (0.07, 0.09, 0.07), 8)

# --- the great green dome on the front lawn --------------------------------------------------
dome = at(760, 1231)
SIZE = np.array([0.60, 0.50, 0.505])  # half width, height, half depth
rings = [
    dome + SIZE * np.stack([np.cos(FULL) * np.cos(t), 0 * FULL + np.sin(t), np.sin(FULL) * np.cos(t)], 1)
    for t in np.linspace(0, np.pi / 2, 14)
]
model.solid("dome", "team", np.concatenate([np.tile(dome, (len(FULL), 1)), *rings]), ring_faces(15, len(FULL)))
hoop("dome_kerb", "copper", dome, 0.605, 0.515, 0.03, 0.045)


def on_dome(polar, turn):
    """A point on the dome: 0 the top, 90 the ground; turn 0 right, 90 front (degrees)."""
    p, a = np.radians(polar), np.radians(turn)
    return dome + SIZE * 1.01 * np.stack([np.sin(p) * np.cos(a), np.cos(p), np.sin(p) * np.sin(a)], -1)


hexagon = np.arange(0, 360, 60)
corners = [on_dome(33, a) for a in hexagon]
for i, a in enumerate(hexagon):
    b = a + np.linspace(0, 60, 6)
    model.tube("dome_rib", "copper", on_dome(33 + 0 * b, b), 0.036, 7)
    if i in (0, 2, 3, 5, 1 + 3 * (a > 180)):
        t = np.linspace(33, 90, 9)
        model.tube("dome_rib", "copper", on_dome(t, a + 0 * t), 0.036, 7)
for a in (22, 125, 200, 318):
    foot = oval(dome, 0.60, 0.51, np.radians(a), 0.03)
    model.tube(
        "dome_peg",
        "copper",
        [foot, foot + (foot - dome) * [0.10, 0, 0.10], foot + (foot - dome) * [0.17, 0, 0.17]],
        [0.05, 0.036, 0.024],
        7,
    )

# --- the turntable pod, lower right, with its four arms --------------------------------------
table = at(1221, 1272)
TOP = 0.28  # height of its rim
drum(
    "table",
    "copper",
    table,
    [(0, 0), (0.40, 0), (0.46, 0.10), (0.51, TOP - 0.05), (0.51, TOP), (0.46, TOP + 0.02), (0, TOP)],
    0.90,
)
hoop("table_rim", "copper_light", table, 0.50, 0.45, TOP, 0.034)
drum(
    "table_glass",
    "team",
    table,
    [(0, TOP), (0.46, TOP), (0.42, TOP + 0.045), (0.24, TOP + 0.08), (0, TOP + 0.09)],
    0.88,
)
for rib in (
    ((1222, 1216), (1190, 1192), (1140, 1172)),
    ((1222, 1216), (1238, 1180), (1262, 1148)),
    ((1222, 1216), (1282, 1228), (1338, 1252)),
    ((1222, 1216), (1180, 1258), (1155, 1310)),
):
    mark("table_rib", "copper", rib, [0.06, 0.035, 0.045], "table_glass", sides=8)
for (x, y), angle, feet in (
    ((1210, 1112), -92, ((1110, 1050), (1268, 1042))),
    ((1392, 1216), -8, ((1468, 1138), (1476, 1278))),
    ((1250, 1392), 82, ((1175, 1472), (1340, 1458))),
    ((1044, 1256), 176, ((974, 1208), (974, 1336))),
):
    turn = np.radians(angle)
    block = at(x, y)
    box("arm", "steel", block, (0.17, 0.15), 0.0, 0.20, turn, 0.92)
    box("arm_plate", "steel_light", block, (0.09, 0.08), 0.20, 0.215, turn, 0.9)
    out = np.array([np.cos(turn), 0, np.sin(turn)])
    for s in (-1, 1):
        side = np.array([-np.sin(turn), 0, np.cos(turn)]) * s
        model.tube(
            "arm_edge",
            "copper",
            [
                block + side * 0.15 - out * 0.20 + UP * 0.2,
                block + side * 0.145 + UP * 0.2,
                block + side * 0.15 + out * 0.17 + UP * 0.16,
            ],
            0.026,
            6,
        )
    model.tube(
        "arm_edge",
        "copper",
        [block + out * 0.17 + np.array([-np.sin(turn), 0, np.cos(turn)]) * s + UP * 0.16 for s in (-0.15, 0, 0.15)],
        0.03,
        6,
    )
    for foot in feet:
        end = at(*foot, 0.05)
        start = block + out * 0.15 + UP * 0.14 + (end - block) * [0.25, 0, 0.25]
        model.tube("arm_leg", "copper", [start, (start + end) / 2 + UP * 0.03, end], [0.04, 0.032, 0.03], 7)
        model.ellipsoid("arm_foot", "copper_light", end + UP * 0.02, (0.075, 0.06, 0.075), 8)
box("arm_light", "copper_light", at(1208, 1052), (0.11, 0.09), 0, 0.12, 0, 0.8)
box("arm_light", "copper_light", at(986, 1256), (0.09, 0.09), 0, 0.12, 0, 0.8)

# --- the copper frame on the infield ---------------------------------------------------------
BEAM = 0.09
lozenge = [(490, 838), (738, 980), (978, 806), (727, 672)]
for (x0, y0), (x1, y1) in zip(lozenge, lozenge[1:] + lozenge[:1]):
    model.tube("frame", "copper", [at(x0, y0, BEAM), at(x1, y1, BEAM)], 0.082, 6, smooth=False)
for x, y in lozenge[:3]:
    box("frame_block", "copper", at(x, y), (0.11, 0.10), 0, 0.16, 0, 0.9)
    model.ellipsoid("frame_block", "copper_light", at(x, y, 0.17), (0.03, 0.02, 0.03), 5)
for x0, y0, x1, y1 in ((632, 905, 568, 944), (858, 886, 918, 938), (836, 742, 894, 694), (640, 752, 574, 706)):
    model.tube("frame", "copper", [at(x0, y0, BEAM), at(x1, y1, BEAM * 0.8)], 0.062, 6, smooth=False)
pipe("frame_hook", "copper", [(850, 905, 0.08), (825, 930, 0.05), (816, 966, 0.03)], [0.05, 0.03, 0.015], 6)
for leg in (
    ((990, 838, 0.16), (988, 880, 0.10), (988, 922, 0.03)),
    ((1006, 842, 0.16), (1050, 890, 0.12), (1068, 930, 0.08), (1058, 984, 0.03)),
    ((1030, 868, 0.13), (1076, 894, 0.10), (1096, 940, 0.03)),
):
    pipe("prop", "copper", leg, [0.05, 0.042, 0.045], 7)
pipe(
    "bent_bar",
    "copper_light",
    [(1212, 768, 0.05), (1262, 790, 0.06), (1300, 838, 0.06), (1328, 894, 0.05)],
    [0.035, 0.035, 0.04, 0.055],
    8,
)
model.ellipsoid("bent_bar", "copper_light", at(1212, 768, 0.05), 0.045, 7)
for x, y, rx, rz in ((946, 480, 0.082, 0.125), (821, 1018, 0.078, 0.092)):
    hoop("sign_ring", "team", at(x, y), rx, rz, 0.03, 0.032, 8)
pipe("sign", "steel_dark", [(922, 388, 0.03), (936, 386, 0.05), (944, 372, 0.03)], [0.03, 0.045, 0.012], 6)

model.save(HERE / "racetrack2b0.glb")
