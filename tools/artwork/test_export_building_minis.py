"""export_building_minis.py: premultiplied resampling and the committed icons
matching their HD game frames."""

import unittest

import numpy as np

from tools.artwork import export_building_minis as tool
from tools.artwork import highres_pack


class ResampleTests(unittest.TestCase):
    def test_transparent_pixels_add_no_colour_fringe(self):
        pixels = np.zeros((64, 64, 4), np.uint8)
        pixels[..., :3] = (0, 255, 0)  # hidden colour under zero alpha
        pixels[16:48, 16:48] = (200, 40, 40, 255)
        hd = tool.resize(pixels, (32, 32))
        classic = tool.area_average(hd)
        for image in (hd, classic):
            visible = image[image[..., 3] > 0]
            self.assertTrue(len(visible))
            self.assertLessEqual(int(visible[:, 1].max()), 42)
            self.assertFalse(image[image[..., 3] == 0].any())
        self.assertEqual(classic.shape, (8, 8, 4))
        self.assertEqual(tuple(classic[4, 4]), (200, 40, 40, 255))


class CommittedIconTests(unittest.TestCase):
    def test_every_building_icon_is_covered(self):
        self.assertIn("barracks0b0", tool.FRAMES)
        self.assertIn("buildingsite3", tool.FRAMES)
        self.assertGreaterEqual(len(tool.FRAMES), 39)

    def test_listed_icons_are_current_and_four_times_classic(self):
        results = {frame_id: tool.compute(frame_id) for frame_id in tool.FRAMES}
        self.assertEqual(tool.stale(results), [])
        for frame_id, layers in results.items():
            self.assertTrue(layers)
            for classic, hd in layers.values():
                self.assertEqual(hd.shape[:2], (classic.shape[0] * highres_pack.SCALE,
                                                classic.shape[1] * highres_pack.SCALE))


if __name__ == "__main__":
    unittest.main()
