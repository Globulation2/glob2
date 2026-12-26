#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build and preview hand-made building models, offline.

A model is a Python script beside its GLB in `content-src/gfx/authored/buildings/`.
It traces the frame's sprite with `SpriteView`, adds parts to a `Model` and saves
`<frame>.glb`, from which `mesh_shadows.py` casts the building's shadow. One unit is
one map tile, Y is up and +Z faces the viewer.

    python tools/artwork/building_mesh.py MODEL.glb PREVIEW.png [--sprite BASE.png TEAM.png]

draws the model from the game's angle and four others, after the sprite.
Needs the environment in tools/artwork/ai/requirements-mesh.txt.
"""
import argparse
import json
import math
import struct
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

import numpy as np
from PIL import Image
from scipy.spatial import ConvexHull

ELEVATION_DEG = 59.6  # the sprites' shared 3/4 view (mesh_shadows.ELEVATION_DEG)
CREASE = math.cos(math.radians(40))  # smooth shading stops at sharper edges


class SpriteView:
    """Turns a sprite pixel, at a chosen height, into a world point. `size` is the traced
    image's width in pixels and `tiles` its width in map tiles (HD sprites: 128 px a tile)."""

    def __init__(self, size, tiles):
        self.size, self.tiles = size, tiles
        self.sin, self.cos = math.sin(math.radians(ELEVATION_DEG)), math.cos(math.radians(ELEVATION_DEG))

    def __call__(self, x, y, height=0.0):
        across, down = ((v / self.size - 0.5) * self.tiles for v in (x, y))
        return np.array([across, height, (down + height * self.cos) / self.sin])


def unit(v):
    return v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-9)


def spline(points, steps=12, closed=True):
    """Catmull-Rom curve through the points."""
    points = np.asarray(points, float)
    n = len(points)

    def at(i):
        return points[i % n if closed else min(max(i, 0), n - 1)]

    out = []
    for i in range(n if closed else n - 1):
        a, b, c, d = (at(i + k) for k in (-1, 0, 1, 2))
        for t in np.linspace(0, 1, steps, endpoint=False):
            out.append(0.5 * (2 * b + (c - a) * t + (2 * a - 5 * b + 4 * c - d) * t**2 + (3 * b - a - 3 * c + d) * t**3))
    if not closed:
        out.append(points[-1])
    return np.array(out)


def ring_faces(rings, around, wrap=False):
    """Triangles joining consecutive rings of `around` points each."""
    faces = []
    for j in range(rings if wrap else rings - 1):
        for i in range(around):
            k = (i + 1) % around
            a, b, c, d = j * around + i, j * around + k, (j + 1) % rings * around + i, (j + 1) % rings * around + k
            faces += [(a, c, b), (b, c, d)]
    return faces


def surface(field, low, high, step):
    """Where `field(x, y, z)` crosses zero (negative inside), as a smooth mesh facing out.
    One vertex per grid cell the surface passes through, joined across the crossed edges."""
    axes = [np.arange(a, b + step, step) for a, b in zip(low, high)]
    value = field(*np.meshgrid(*axes, indexing="ij", sparse=True))
    inside, shape = value < 0, np.array(value.shape) - 1
    total, crossings = np.zeros((*shape, 3)), np.zeros(shape)
    cell = np.stack(np.meshgrid(*map(np.arange, shape), indexing="ij"), -1).astype(float)
    corner = [np.s_[:-1], np.s_[1:]]
    for axis in range(3):
        for i, j in ((0, 0), (0, 1), (1, 0), (1, 1)):
            place = np.insert([i, j], axis, 0)
            start, end = (tuple(corner[p] for p in place + (np.arange(3) == axis) * k) for k in (0, 1))
            hit = inside[start] != inside[end]
            point = cell + place
            with np.errstate(divide="ignore", invalid="ignore"):
                point[..., axis] += value[start] / (value[start] - value[end])
            total[hit] += point[hit]
            crossings += hit
    used = crossings > 0
    index = np.full(shape, -1)
    index[used] = np.arange(used.sum())
    vertices = total[used] / crossings[used][:, None] * step + [a[0] for a in axes]
    faces = []
    for axis in range(3):
        u, v = (axis + 1) % 3, (axis + 2) % 3
        here = np.moveaxis(inside, (axis, u, v), (0, 1, 2))
        cells = np.moveaxis(index, (axis, u, v), (0, 1, 2))
        for flip in (False, True):
            a, b, c = np.nonzero((here[:-1] != here[1:]) & (here[:-1] == (not flip)))
            keep = (b > 0) & (c > 0) & (b < cells.shape[1]) & (c < cells.shape[2])
            a, b, c = a[keep], b[keep], c[keep]
            quad = np.stack([cells[a, b - 1, c - 1], cells[a, b, c - 1], cells[a, b, c], cells[a, b - 1, c]], 1)
            quad = quad[:, ::-1] if flip else quad
            faces += [quad[:, [0, 1, 2]], quad[:, [0, 2, 3]]]
    return vertices, np.concatenate(faces)


def vertex_normals(vertices, faces):
    """Smooth normals of an indexed mesh."""
    a, b, c = np.moveaxis(np.asarray(vertices)[faces], 1, 0)
    cross = np.cross(b - a, c - a)
    normal = np.zeros_like(vertices)
    for k in range(3):
        np.add.at(normal, faces[:, k], cross)
    return unit(normal)


class Model:
    """Named, coloured parts. `materials`: {name: (sRGB colour 0-255, roughness)}."""

    def __init__(self, name, materials):
        self.name, self.materials = name, materials
        self.parts = {}  # (name, material): [(triangles, normals)]
        self.opening = None  # outline of a `pit`

    def add(self, name, material, vertices, faces, smooth=True):
        """A surface whose faces already point outward (counter-clockwise)."""
        vertices, faces = np.asarray(vertices, float), np.asarray(faces, int)
        triangles = vertices[faces]
        cross = np.cross(triangles[:, 1] - triangles[:, 0], triangles[:, 2] - triangles[:, 0])
        real = np.linalg.norm(cross, axis=1) > 1e-10
        triangles, faces, cross = triangles[real], faces[real], cross[real]
        flat = unit(cross)
        normals = np.repeat(flat[:, None], 3, 1)
        if smooth:  # average the faces meeting at each corner, except across creases
            _, corner = np.unique(np.round(vertices, 5), axis=0, return_inverse=True)
            corner = corner.ravel()[faces]
            meeting = {}
            for face, corners in enumerate(corner):
                for c in corners:
                    meeting.setdefault(c, []).append(face)
            for face, corners in enumerate(corner):
                for k, c in enumerate(corners):
                    near = np.array(meeting[c])
                    normals[face, k] = cross[near[flat[near] @ flat[face] > CREASE]].sum(0)
            normals = unit(normals)
        self.parts.setdefault((name, material), []).append((triangles, normals))

    def solid(self, name, material, vertices, faces, smooth=True):
        """A closed surface, turned the right way out."""
        vertices, faces = np.asarray(vertices, float), np.asarray(faces, int)
        a, b, c = np.moveaxis(vertices[faces] - vertices.mean(0), 1, 0)
        if np.einsum("ij,ij->", a, np.cross(b, c)) < 0:
            faces = faces[:, ::-1]
        self.add(name, material, vertices, faces, smooth)

    def tube(self, name, material, path, radius, sides=10, flatten=None, closed=False, smooth=True):
        """A round bar along a path; `radius` may vary along it. `flatten` (one direction
        for the whole path or one per point) halves its thickness that way."""
        path = np.asarray(path, float)
        count = len(path)
        radius = np.broadcast_to(radius, count)
        along = unit(np.roll(path, -1, 0) - np.roll(path, 1, 0) if closed else np.gradient(path, axis=0))
        if flatten is None:
            side, thin = unit(np.cross(along[0], [0.3, 1, 0.2])), []
            for direction in along:  # carried along the path, so the bar does not twist
                side = unit(side - direction * (side @ direction))
                thin.append(side)
            thin, squash = np.array(thin), 1.0
        else:
            flatten = np.broadcast_to(np.asarray(flatten, float), path.shape)
            thin, squash = unit(flatten - along * (flatten * along).sum(1, keepdims=True)), 0.5
        wide = np.cross(along, thin)
        angle = np.linspace(0, 2 * np.pi, sides, endpoint=False)[None, :, None]
        rings = path[:, None] + radius[:, None, None] * (np.cos(angle) * squash * thin[:, None] + np.sin(angle) * wide[:, None])
        vertices, faces = rings.reshape(-1, 3), ring_faces(count, sides, closed)
        if not closed:  # caps
            start, end, last = count * sides, count * sides + 1, (count - 1) * sides
            vertices = np.vstack([vertices, path[0], path[-1]])
            for i in range(sides):
                k = (i + 1) % sides
                faces += [(start, i, k), (end, last + k, last + i)]
        self.solid(name, material, vertices, faces, smooth)

    def lathe(self, name, material, centre, profile, sides=48):
        """A (radius, height) profile turned about the vertical axis at `centre`."""
        angle = np.linspace(0, 2 * np.pi, sides, endpoint=False)
        rings = [np.stack([r * np.cos(angle), np.full(sides, y), r * np.sin(angle)], 1) for r, y in profile]
        self.solid(name, material, np.concatenate(rings) + centre, ring_faces(len(profile), sides))

    def ellipsoid(self, name, material, centre, radii, detail=16, smooth=True):
        radii = np.broadcast_to(radii, 3)
        angle = np.linspace(0, 2 * np.pi, 2 * detail, endpoint=False)
        rings = [np.stack([np.sin(t) * np.cos(angle), np.full(len(angle), np.cos(t)), np.sin(t) * np.sin(angle)], 1)
                 for t in np.linspace(0, np.pi, detail + 1)]
        self.solid(name, material, np.concatenate(rings) * radii + centre, ring_faces(detail + 1, 2 * detail), smooth)

    def loft(self, name, material, bottom, top):
        """A flat-shaded solid between two convex outlines with the same number of points."""
        n = len(bottom)
        faces = [f for i in range(n) for f in ((i, (i + 1) % n, n + (i + 1) % n), (i, n + (i + 1) % n, n + i))]
        faces += [f for i in range(1, n - 1) for f in ((0, i + 1, i), (n, n + i, n + i + 1))]
        self.solid(name, material, np.vstack([bottom, top]), faces, smooth=False)

    def boulder(self, name, material, ground, radii, seed):
        """A faceted rock resting on the point `ground`; another seed gives another rock."""
        rng = np.random.default_rng(seed)
        points = unit(rng.normal(size=(17, 3))) * rng.uniform(0.85, 1.05, (17, 1)) * radii
        points[:, 1] = np.maximum(points[:, 1], -0.6 * radii[1])
        points += np.asarray(ground) - [0, points[:, 1].min(), 0]
        centre, faces = points.mean(0), []
        for a, b, c in ConvexHull(points).simplices:
            outward = np.cross(points[b] - points[a], points[c] - points[a]) @ (points[a] - centre) > 0
            faces.append((a, b, c) if outward else (a, c, b))
        self.add(name, material, points, faces, smooth=False)

    def paint(self, name, vertices, faces, layers, rest):
        """Add a smooth surface in several colours: each (material, value per vertex) in turn takes
        what is left where its value is positive, cut cleanly along the zero line."""
        left = np.concatenate([vertices, vertex_normals(vertices, faces), np.stack([v for _, v in layers], 1)], 1)[faces]
        for k, (material, _) in enumerate(layers):
            positive = left[:, :, 6 + k] > 0
            count = positive.sum(1)
            taken, kept = [left[count == 3]], [left[count == 0]]
            for lone, one, two in ((1, taken, kept), (2, kept, taken)):
                mixed, sign = left[count == lone], positive[count == lone] == (lone == 1)
                first = sign.argmax(1)
                a, b, c = (mixed[np.arange(len(mixed)), (first + i) % 3] for i in range(3))
                ab, ac = (a + (p - a) * (a[:, 6 + k] / (a[:, 6 + k] - p[:, 6 + k]))[:, None] for p in (b, c))
                one.append(np.stack([a, ab, ac], 1))
                two += [np.stack([ab, b, c], 1), np.stack([ab, c, ac], 1)]
            left = np.concatenate(kept)
            self._put(name, material, np.concatenate(taken))
        self._put(name, rest, left)

    def _put(self, name, material, triangles):
        a, b, c = np.moveaxis(triangles[:, :, :3], 1, 0)
        triangles = triangles[np.linalg.norm(np.cross(b - a, c - a), axis=1) > 1e-9]
        if len(triangles):
            self.parts.setdefault((name, material), []).append((triangles[:, :, :3], unit(triangles[:, :, 3:6])))

    def pit(self, name, outline, depth, narrow, bands, floor, lip=0.05):
        """A hole in the ground. `outline` is its edge on the grass (y = 0). Lower down it is seen
        `narrow` times as large (at the bottom) against its near edge, so nothing of it shows outside
        the opening. `bands` are the wall's (material, share of the depth it ends at), `floor` the
        bottom's material. Returns place(turn, share): a point on the wall, `turn` 0 to 1 round it."""
        outline = np.asarray(outline, float) * [1, 0, 1]
        middle, count = outline.mean(0), len(outline)
        tilt = 1 / math.tan(math.radians(ELEVATION_DEG))  # how far back a unit lower shows at the same pixel

        def ring(share, edge):
            near = np.array([middle[0], 0, edge[:, 2].max()])
            return near + (edge - near) * (1 - (1 - narrow) * share) - np.array([0, 1, tilt]) * depth * share

        inside = middle + (outline - middle) * (1 - lip / np.ptp(outline[:, 0]) * 2)
        top = 0.0
        for material, end in bands:
            self.solid(name, material, np.concatenate([ring(top, inside), ring(end, inside), ring(end, outline),
                                                       ring(top, outline)]), ring_faces(4, count, wrap=True))
            top = end
        base = ring(1, inside)
        heart = np.tile(base.mean(0), (count, 1))
        down = np.array([0, 0.03, 0])
        self.solid(name + "_floor", floor, np.concatenate([heart, base, base - down, heart - down]),
                   ring_faces(4, count), smooth=False)
        self.opening = outline
        return lambda turn, share: ring(share, inside)[int(turn * count) % count]

    def save(self, path):
        """Write a GLB, its footprint centred on the origin and its base at y = 0. A model with a
        `pit` keeps the grass at y = 0 and records the opening's outline in the asset's extras."""
        corners = np.concatenate([t.reshape(-1, 3) for pieces in self.parts.values() for t, _ in pieces])
        low, high = corners.min(0), corners.max(0)
        shift = np.array([-(low[0] + high[0]) / 2, -low[1], -(low[2] + high[2]) / 2])
        asset = {"version": "2.0", "generator": "glob2 tools/artwork/building_mesh.py"}
        if self.opening is not None:
            shift[1] = 0
            asset["extras"] = {"opening": (self.opening + shift)[:, [0, 2]].round(4).tolist()}
        data, views, accessors, meshes, count = b"", [], [], [], 0
        names = list(self.materials)

        def accessor(array, kind, component, target, **extra):
            nonlocal data
            views.append({"buffer": 0, "byteOffset": len(data), "byteLength": array.nbytes, "target": target})
            data += array.tobytes()
            accessors.append({"bufferView": len(views) - 1, "componentType": component, "count": len(array),
                              "type": kind, **extra})
            return len(accessors) - 1

        for (name, material), pieces in self.parts.items():
            points = np.concatenate([t.reshape(-1, 3) for t, _ in pieces]) + shift
            normals = np.concatenate([n.reshape(-1, 3) for _, n in pieces])
            shared, index = np.unique(np.round(np.hstack([points, normals]), 5).astype("<f4"), axis=0, return_inverse=True)
            points = shared[:, :3].copy()
            attributes = {
                "POSITION": accessor(points, "VEC3", 5126, 34962, min=points.min(0).tolist(), max=points.max(0).tolist()),
                "NORMAL": accessor(unit(shared[:, 3:]).astype("<f4"), "VEC3", 5126, 34962)}
            indices = accessor(index.ravel().astype("<u4"), "SCALAR", 5125, 34963)
            count += index.size // 3
            meshes.append({"name": name, "primitives": [
                {"attributes": attributes, "indices": indices, "material": names.index(material)}]})
        nodes = [{"name": mesh["name"], "mesh": i} for i, mesh in enumerate(meshes)]
        nodes.append({"name": self.name, "children": list(range(len(meshes)))})
        materials = []
        for name, (colour, roughness) in self.materials.items():
            linear = [c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4 for c in np.array(colour) / 255]
            materials.append({"name": name, "pbrMetallicRoughness": {
                "baseColorFactor": [*map(float, linear), 1.0], "metallicFactor": 0, "roughnessFactor": roughness}})
        document = json.dumps({
            "asset": asset, "scene": 0,
            "scenes": [{"nodes": [len(nodes) - 1]}], "nodes": nodes, "meshes": meshes, "materials": materials,
            "accessors": accessors, "bufferViews": views, "buffers": [{"byteLength": len(data)}]}).encode()
        document += b" " * (-len(document) % 4)
        Path(path).write_bytes(struct.pack("<4sII", b"glTF", 2, 28 + len(document) + len(data))
                               + struct.pack("<I4s", len(document), b"JSON") + document
                               + struct.pack("<I4s", len(data), b"BIN\0") + data)
        print(f"{path}: {count} triangles, {len(meshes)} parts, size {(high - low).round(2).tolist()} tiles")


# --- preview ---------------------------------------------------------------------------

GRASS = np.array([0.27, 0.43, 0.24])
SUN = unit(np.array([-0.5, 0.85, 0.42]))


def opening(path):
    """The outline of a model's pit on the grass, as (x, z) points, or None."""
    data = Path(path).read_bytes()
    size = struct.unpack("<I", data[12:16])[0]
    outline = json.loads(data[20:20 + size])["asset"].get("extras", {}).get("opening")
    return None if outline is None else np.array(outline)


def lawn(hole):
    """Triangles of the grass, with a hole for a pit."""
    if hole is None:
        return np.array([[[-40, 0, -40], [-40, 0, 40], [40, 0, 40]], [[-40, 0, -40], [40, 0, 40], [40, 0, -40]]], float)
    edge = np.insert(hole, 1, 0.0, axis=1)
    away = edge - edge.mean(0)
    vertices = np.concatenate([edge, edge.mean(0) + away * 40 / np.linalg.norm(away, axis=1)[:, None]])
    return vertices[np.array(ring_faces(2, len(edge)))]


def load(path):
    """(triangles, corner normals, linear face colours, pit outline) of a GLB saved by Model."""
    import trimesh
    scene = trimesh.load(path)
    triangles, normals, colours = [], [], []
    for node in scene.graph.nodes_geometry:
        matrix, name = scene.graph[node]
        mesh = scene.geometry[name].copy()
        mesh.apply_transform(matrix)
        triangles.append(mesh.vertices[mesh.faces])
        normals.append(mesh.vertex_normals[mesh.faces])
        colour = np.array(mesh.visual.material.baseColorFactor[:3], float) / 255
        colours.append(np.tile(colour, (len(mesh.faces), 1)))
    return np.concatenate(triangles), np.concatenate(normals), np.concatenate(colours), opening(path)


def rasterize(triangles, size):
    """Per pixel: depth, triangle (-1: none) and barycentric weights."""
    depth, owner = np.full((size, size), -np.inf), np.full((size, size), -1)
    weights = np.zeros((size, size, 3))
    for index, (a, b, c) in enumerate(triangles):
        x0, y0 = (max(int(min(a[k], b[k], c[k])), 0) for k in (0, 1))
        x1, y1 = (min(int(max(a[k], b[k], c[k])) + 2, size) for k in (0, 1))
        area = (b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1])
        if x1 <= x0 or y1 <= y0 or abs(area) < 1e-9:
            continue
        x, y = np.meshgrid(np.arange(x0, x1) + 0.5 - a[0], np.arange(y0, y1) + 0.5 - a[1])
        v = (x * (c[1] - a[1]) - (c[0] - a[0]) * y) / area
        w = ((b[0] - a[0]) * y - x * (b[1] - a[1])) / area
        u = 1 - v - w
        z = u * a[2] + v * b[2] + w * c[2]
        box = np.s_[y0:y1, x0:x1]
        hit = (u >= 0) & (v >= 0) & (w >= 0) & (z > depth[box])
        depth[box][hit], owner[box][hit] = z[hit], index
        weights[box][hit] = np.stack([u, v, w], -1)[hit]
    return depth, owner, weights


def looking(direction):
    """Rows: screen right, screen down, toward the viewer in `direction`."""
    right = unit(np.cross([0, 1, 0], direction))
    return np.array([right, -np.cross(direction, right), direction])


def render(mesh, yaw_deg, elevation_deg, size=640):
    """A sunlit view with cast shadows, on grass."""
    triangles, normals, colours, hole = mesh
    yaw, elevation = math.radians(yaw_deg), math.radians(elevation_deg)
    toward = np.array([math.sin(yaw) * math.cos(elevation), math.sin(elevation), math.cos(yaw) * math.cos(elevation)])
    ground = lawn(hole)
    every = np.concatenate([triangles, ground])
    every_normal = np.concatenate([normals, np.tile([0.0, 1, 0], (len(ground), 3, 1))])
    every_colour = np.concatenate([colours, np.tile(GRASS**2.2, (len(ground), 1))])

    low, high = triangles.min((0, 1)), triangles.max((0, 1))
    middle = (low + high) / 2
    reach = np.linalg.norm(high - low)  # the whole model fits every view at one scale

    def project(points, rows, pixels, zoom):
        view = (points - middle) @ rows.T
        view[..., :2] = view[..., :2] * zoom / reach * pixels + pixels / 2
        return view

    fine, light_size = size * 2, 1000
    _, owner, weights = rasterize(project(every, looking(toward), fine, 1.1), fine)
    light, _, _ = rasterize(project(triangles, looking(SUN), light_size, 0.98), light_size)
    points = np.einsum("hwk,hwkc->hwc", weights, every[owner])
    normal = unit(np.einsum("hwk,hwkc->hwc", weights, every_normal[owner]))
    seen = project(points, looking(SUN), light_size, 0.98)
    x, y = (np.nan_to_num(seen[..., k]).astype(int) for k in (0, 1))
    lit = np.mean([seen[..., 2] > light[np.clip(y + j, 0, light_size - 1), np.clip(x + i, 0, light_size - 1)] - 0.005 * reach
                   for i in (-2, 0, 2) for j in (-2, 0, 2)], 0)
    shade = 0.30 + 0.18 * normal[..., 1] + 0.85 * lit * np.clip(normal @ SUN, 0, 1)
    image = np.where((owner >= 0)[..., None], np.clip(every_colour[owner] * shade[..., None], 0, 1) ** (1 / 2.2), GRASS)
    return Image.fromarray((image * 255).astype(np.uint8)).resize((size, size), Image.Resampling.BICUBIC)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("model", type=Path)
    parser.add_argument("preview", type=Path)
    parser.add_argument("--sprite", type=Path, nargs="+", default=[], help="HD layers to show first: base, then team")
    parser.add_argument("--jobs", type=int, default=5, help="views drawn in parallel")
    args = parser.parse_args(argv)
    mesh = load(args.model)
    with ProcessPoolExecutor(args.jobs) as pool:
        images = list(pool.map(render, [mesh] * 5, (0, 35, -35, 180, 0), (ELEVATION_DEG, 30, 25, 35, 12)))
    if args.sprite:
        layers = [Image.open(path).convert("RGBA") for path in args.sprite]
        sprite = Image.new("RGBA", layers[0].size, tuple((GRASS * 255).astype(int)) + (255,))
        for layer in layers:
            sprite.alpha_composite(layer)
        scale = 640 / max(sprite.size)
        sprite = sprite.convert("RGB").resize([round(v * scale) for v in sprite.size], Image.Resampling.BICUBIC)
        square = Image.new("RGB", (640, 640), tuple((GRASS * 255).astype(int)))
        square.paste(sprite, ((640 - sprite.width) // 2, (640 - sprite.height) // 2))
        images.insert(0, square)
    sheet = Image.new("RGB", (1920, 1280))
    for i, image in enumerate(images):
        sheet.paste(image, (i % 3 * 640, i // 3 * 640))
    args.preview.parent.mkdir(parents=True, exist_ok=True)
    sheet.save(args.preview)


if __name__ == "__main__":
    main()
