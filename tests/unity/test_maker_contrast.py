"""Keep contrast screening independent of PNG colour management, pose and the SSIM threshold."""
import unittest

import numpy as np

from maker_diagnostics import contrast_map
from maker_tune import measurements, regression, validate_identity


class ContrastTests(unittest.TestCase):
    def test_window_including_reflected_edges(self):
        rng = np.random.default_rng(5)
        rgb = rng.integers(0, 256, (13, 19, 3), dtype="u1")
        rgb[:, 3:12, 1:] = 251
        rgb[2:11, 3:12, 0] = 250
        padded = np.pad(rgb, ((3, 3), (3, 3), (0, 0)), mode="symmetric")
        windows = np.lib.stride_tricks.sliding_window_view(padded, (7, 7), axis=(0, 1))
        expected = np.sqrt(windows.var(axis=(-2, -1), ddof=1).mean(axis=2))
        np.testing.assert_allclose(contrast_map(rgb), expected, rtol=0, atol=1.e-11)
        self.assertEqual(contrast_map(rgb)[6, 7], 0)
        with self.assertRaises(ValueError):
            contrast_map(rgb[:, :, 0])

    def test_reject_blur_and_unrelated_noise(self):
        base = [.53, 25., .85, .77, .36, 27., .5, 25., 12., 8., 7.]
        data = np.tile(base, (12, 4, 1))
        data[:, 1:, 0] += .02
        data[:, 1:, 1] -= .67
        data[:, 1, 9] -= .29
        data[:, 2, 9] += .5
        data[:, 2, 10] += .12
        data[:, 3, 9] += .1
        data[:, 3, 10] -= .03
        result = regression(data, np.arange(12) > 7)
        self.assertEqual([x["eligible"] for x in result["reports"]], [False, False, True])
        self.assertEqual(result["selected"], 3)
        self.assertFalse(result["numericPass"])
        self.assertAlmostEqual(result["effective"]["previewContrast"], 8.1)

    def test_reference_must_stay_fixed_and_neutral_must_match(self):
        legacy = dict(ssim=.6, mae=15., iou=.81, solidIou=.7, core=dict(ssim=.4, mae=22.),
                      anchor=dict(ssim=.56, mae=18.))
        def reading(a=10., b=8.):
            return {**legacy, "anchor": {**legacy["anchor"], "contrast": dict(reference=a, preview=b, mae=6.)}}
        for row in ([legacy, legacy], [legacy, reading()], [reading(), reading(9.)], [reading(), reading(b=-1)]):
            with self.assertRaises(ValueError):
                measurements([row], 2, require_detail=True)
        self.assertEqual(measurements([[legacy]], 1).shape[2], 8)
        data = measurements([[reading(), reading(), reading(b=8.1)]], 3, require_detail=True)
        self.assertEqual(validate_identity(data).shape, (1, 2, 11))
        data[:, 1, 9] += 1.e-6
        with self.assertRaisesRegex(ValueError, "previewContrast"):
            validate_identity(data)
