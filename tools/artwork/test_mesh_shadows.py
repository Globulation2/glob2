"""mesh_shadows.py: alignment recovers a synthetic building's camera, casting follows
the sun and the length, and the gate rejects relief meshes. Needs trimesh
(tools/artwork/ai/requirements-mesh.txt); skipped without it."""

import json
import math
from pathlib import Path
import tempfile
import unittest

import numpy as np
from PIL import Image

try:
    import trimesh
except ImportError:  # the optional mesh environment
    trimesh = None

from tools.artwork import cast_shadows
from tools.artwork import mesh_shadows as tool


def sprite_of(points, params, elevation, shape):
    """The silhouette a mesh would draw at a known camera (the test's 'artist')."""
    xy, _ = tool.project(points, params, elevation)
    return tool.splat(xy, shape)


@unittest.skipIf(trimesh is None, "needs the mesh environment")
class MeshTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.dir = Path(self.temp.name)

    def box(self, name, extents, tower=False):
        """A GLB (y up): a block, with a tall thin tower at one corner if asked."""
        mesh = trimesh.creation.box(extents=extents)
        mesh.apply_translation((0, extents[1] / 2, 0))
        if tower:
            spire = trimesh.creation.box(extents=(extents[0] / 6, extents[1] * 3, extents[2] / 6))
            spire.apply_translation((extents[0] / 3, extents[1] * 1.5, -extents[2] / 3))
            mesh = trimesh.util.concatenate([mesh, spire])
        path = self.dir / f"{name}.glb"
        mesh.export(path)
        return path

    def test_alignment_recovers_a_known_camera(self):
        points = tool.load_points(self.box("hut", (1.0, 0.4, 0.7), tower=True), count=60000)
        elevation = math.radians(tool.ELEVATION_DEG)
        truth = (math.radians(30), 0.0, math.log(150), 120.0, 140.0)
        target = sprite_of(points, truth, elevation, (256, 256))
        params, mirrored, fit = tool.align(points, target, elevation)
        self.assertGreater(fit, 0.9)
        xy, _ = tool.project(points * ((-1, 1, 1) if mirrored else 1), params, elevation)
        self.assertGreater(tool.tolerant_fit(tool.splat(xy, target.shape), target, 3), 0.97)

    def test_a_point_casts_along_the_sun_by_its_length(self):
        shape = (200, 200)
        for length in (0.45, 1.1):
            shadow = tool.cast(np.array([50.0]), np.array([40.0]), np.array([60.0]), shape, length=length)
            ys, xs = np.nonzero(shadow)
            throw = 61.5 * length  # the height bin's centre (60 // 3 + 0.5) * 3
            self.assertEqual(xs.min(), 50)
            self.assertEqual(ys.min(), 100)  # the ground point: 60 px below
            self.assertAlmostEqual(xs.max(), 50 + round(throw * cast_shadows.SHADOW[0]), delta=1)
            self.assertAlmostEqual(ys.max(), 100 + round(throw * cast_shadows.SHADOW[1]), delta=1)

    def test_a_pit_casts_only_what_rises_above_the_grass(self):
        pit = trimesh.creation.box(extents=(2, 1, 2))
        pit.apply_translation((0, -0.5, 0))
        post = trimesh.creation.box(extents=(0.2, 1.5, 0.2))
        post.apply_translation((0, -0.25, 0))  # from the pit's floor to half a tile above the grass
        path = self.dir / "pit.glb"
        trimesh.util.concatenate([pit, post]).export(path)
        points = tool.load_points(path, count=20000)
        level = tool.grass_level(path)
        hs = tool.heights(points, (0, 0, math.log(200), 0, 0), math.radians(60), ground=level)
        self.assertAlmostEqual(hs.max(), 0.5 / 2 * 200 * math.cos(math.radians(60)), delta=0.5)  # 2 tiles are 1 unit
        self.assertTrue((hs[points[:, 2] <= level] == 0).all())
        self.assertIsNone(tool.grass_level(self.box("hut", (1.0, 0.4, 0.7))))

    def test_throws_are_capped(self):
        shadow = tool.cast(np.array([10.0]), np.array([10.0]), np.array([600.0]), (1000, 1000), length=1.1)
        ys, _ = np.nonzero(shadow)
        self.assertLessEqual(ys.max(), 610 + round(tool.CAP * cast_shadows.SHADOW[1]) + 1)

    def test_gate_rejects_a_relief_and_keeps_a_solid(self):
        sprite_dir = self.dir / "sprites"
        sprite_dir.mkdir()
        results = {}
        for name, extents in (("solid", (1.0, 0.5, 0.9)), ("relief", (1.0, 0.9, 0.08))):
            mesh = self.box(name, extents)
            points = tool.load_points(mesh, count=60000)
            body = sprite_of(points, (0.0, 0.0, math.log(120), 100.0, 110.0), math.radians(tool.ELEVATION_DEG),
                             (224, 224))
            rgba = np.zeros(body.shape + (4,), np.uint8)
            rgba[body] = (180, 160, 140, 255)
            Image.fromarray(rgba).save(sprite_dir / f"{name}.png")
            results[name] = tool.evaluate((name, 1, mesh, sprite_dir / f"{name}.png", None,
                                           tool.ELEVATION_DEG, 0.6, (0.6,)))
        self.assertTrue(results["solid"]["passed"], results["solid"]["reasons"])
        self.assertFalse(results["relief"]["passed"])
        self.assertIn("relief", " ".join(results["relief"]["reasons"]))
        mask = results["solid"]["mask"]
        self.assertGreaterEqual(mask.shape[0], 224)
        self.assertGreater(int(mask.max()), 200)

    def test_record_keeps_mesh_camera_and_length(self):
        mesh = self.box("hut", (1.0, 0.5, 0.9))
        points = tool.load_points(mesh, count=60000)
        body = sprite_of(points, (0.3, 0.0, math.log(120), 100.0, 110.0), math.radians(tool.ELEVATION_DEG),
                         (224, 224))
        rgba = np.zeros(body.shape + (4,), np.uint8)
        rgba[body] = (180, 160, 140, 255)
        Image.fromarray(rgba).save(self.dir / "hut.png")
        (self.dir / "hut.json").write_text(json.dumps(dict(model="m", endpoint="e", mesh_sha256="a" * 64,
                                                           input_sha256="b" * 64, sources={})))
        result = tool.evaluate(("hut", 1, mesh, self.dir / "hut.png", None, tool.ELEVATION_DEG, 0.45, ()))
        entry = tool.record(result, self.dir / "hut.png", None, 0.45)
        self.assertEqual(entry["shadow"]["length"], 0.45)
        self.assertEqual(entry["camera"]["elevation_deg"], tool.ELEVATION_DEG)
        self.assertEqual(entry["mesh_sha256"], "a" * 64)

    def test_a_hand_made_model_replaces_the_staged_seeds(self):
        staged = self.dir / "staged" / "hut"
        staged.mkdir(parents=True)
        (staged / "seed1.glb").write_bytes(b"")
        self.assertEqual(tool.candidates(self.dir / "staged", "hut", self.dir), [staged / "seed1.glb"])
        self.assertEqual(tool.candidates(None, "hut", self.dir), [])
        (self.dir / tool.AUTHORED).mkdir(parents=True)
        model = self.box("hut", (1.0, 0.5, 0.9)).rename(self.dir / tool.AUTHORED / "hut.glb")
        self.assertEqual(tool.candidates(self.dir / "staged", "hut", self.dir), [model])
        self.assertIsNone(tool.seed_of(model))
        variant = tool.AUTHORED / "hut0b0.glb"
        (self.dir / variant).write_bytes(b"")
        self.assertEqual(tool.candidates(None, "hut0b1", self.dir), [self.dir / variant])
        self.assertEqual(tool.candidates(None, "hut0c0", self.dir), [])
        source = tool.mesh_source({"mesh": str(model), "seed": None}, self.dir)
        self.assertEqual(source, {"model": "hand-made", "mesh": (tool.AUTHORED / "hut.glb").as_posix(),
                                  "mesh_sha256": tool.sha(model)})

    def test_a_damaged_variant_loses_what_its_sprite_lost(self):
        mesh = self.box("hut", (1.0, 0.4, 0.7), tower=True)
        points = tool.load_points(mesh, count=60000)
        body = sprite_of(points, (0.0, 0.0, math.log(120), 100.0, 130.0), math.radians(tool.ELEVATION_DEG),
                         (224, 224))
        damaged = body.copy()
        damaged[:np.nonzero(body.any(1))[0].min() + 40] = False  # the top of the tower
        for name, mask in (("whole", body), ("damaged", damaged)):
            rgba = np.zeros(mask.shape + (4,), np.uint8)
            rgba[mask] = (180, 160, 140, 255)
            Image.fromarray(rgba).save(self.dir / f"{name}.png")

        def cast(name, intact=None):
            return tool.evaluate(("hut", None, mesh, self.dir / f"{name}.png", None, tool.ELEVATION_DEG, 0.6, (),
                                  {"strip": True}, intact))

        whole, cut = cast("whole"), cast("damaged", (self.dir / "whole.png", None))
        self.assertEqual(whole["camera"], cut["camera"])
        self.assertLess(cut["metrics"]["max_height_hd"], whole["metrics"]["max_height_hd"] - 20)
        self.assertGreater(cut["metrics"]["silhouette_fit"], 0.95)


class AuthoredModelTests(unittest.TestCase):
    def test_committed_shadows_come_from_the_committed_models(self):
        frames = tool.modelled_frames(cast_shadows.load_specs())
        self.assertGreater(len(frames), 30)
        for frame in frames:
            model, = tool.candidates(None, frame)
            entry = json.loads((tool.ROOT / tool.OUTPUT / f"{frame}.json").read_text())
            self.assertEqual(entry["mesh"], model.relative_to(tool.ROOT).as_posix())
            self.assertEqual(entry["mesh_sha256"], tool.sha(model), f"{frame}: rerun mesh_shadows.py")


if __name__ == "__main__":
    unittest.main()
