import unittest

import cv2
import numpy as np

from maker_texture import aggregate, detail, interior, metrics


class TextureChecks(unittest.TestCase):
    def test_edge_and_background_exclusion(self):
        a = np.full((25, 30, 3), 90, "u1")
        bg = np.zeros_like(a)
        b = a.copy()
        b[7, 23] = 6
        part = np.ones(a.shape[:2], "u1")
        part[:, 15:] = 4
        part[14:, 22:] = 8
        kept = interior(a, bg, b, bg, part)
        self.assertTrue(kept[8, 7])
        self.assertFalse(kept[7, 23])
        self.assertFalse(kept[:, 12:18].any())
        self.assertFalse(kept[14:, 22:].any())

    def test_separate_low_contrast_from_phase(self):
        y, x = np.mgrid[0:96, 0:96]
        gray = np.rint(120 + 56 * np.sin(x / 11) + 42 * np.cos((x + y) * 1.6)).astype("u1")
        rgb = np.repeat(gray[:, :, None], 3, axis=2)

        def measure(image):
            return detail(image, y.ravel(), x.ravel())

        ref = measure(rgb)
        same = metrics(ref, ref)
        np.testing.assert_allclose(same["correlation"], np.ones(4), atol=1e-5)
        preview = measure(cv2.GaussianBlur(rgb, (11, 11), 2.) // 2)
        rec = aggregate([metrics(ref, preview)])
        self.assertIn("compressed luminance range", rec["hints"])
        self.assertIn("texture filtering or missing layers", rec["hints"])
        self.assertLess(rec["preview"][2], .1 * rec["reference"][2])
        moved = aggregate([metrics(ref, measure(np.roll(rgb, 33, axis=1)))])
        self.assertIn("pose, binding or occlusion", moved["hints"])

    def test_flat_regions_and_zero_samples(self):
        x = np.full((80, 5), 0., "f")
        rec = aggregate([metrics(x, x)])
        self.assertTrue(np.isfinite(rec["correlation"]).all())
        self.assertEqual(aggregate([]), {"points": 0})
        with self.assertRaises(ValueError):
            metrics(x, x[:-1])


if __name__ == "__main__":
    unittest.main()
