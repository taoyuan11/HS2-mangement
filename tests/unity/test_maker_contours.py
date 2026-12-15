"""Synthetic symmetry and palette checks for the contour search."""
import unittest

import numpy as np

from maker_contours import KNOTS, PROFILES, design, factors, section, shader


class ContourTests(unittest.TestCase):
    def setUp(self):
        self.rest = {
            "cf_J_ArmUp00_L": np.array([1., 13., 0.]),
            "cf_J_Hand_L": np.array([3., 11., 1.]),
            "cf_J_Hips": np.array([0., 9., 0.]),
            "cf_J_Foot01_L": np.array([1., 1., 0.]),
            "cf_J_Head": np.array([0., 15., 0.]),
        }
        self.palette = dict(zip(self.rest, [5, 7, 0, 10, 4], strict=True))
        self.source = "f.p = mul(float4(f.world, 1), vp);"

    def test_regions_mirror_and_follow_rig(self):
        samples = {"torso": [.8, 11., .32], "sleeves": [2., 12., .5],
                   "legs": [.9, 5., .25], "hair": [.62, 15.38, -.67]}
        for name, point in samples.items():
            with self.subTest(name):
                p = np.array([point, [-point[0], *point[1:]], [42, 45, 25]])
                u, f, x, weight = section(name, p, self.rest)
                self.assertAlmostEqual(x[0], -x[1])
                for a in (u, f, weight):
                    self.assertAlmostEqual(a[0], a[1])
                self.assertGreater(weight[0], .8)
                self.assertEqual(weight[-1], 0)
                delta = np.array([0., 5., 0.])
                shifted = {k: v + delta for k, v in self.rest.items()}
                np.testing.assert_allclose(section(name, p + delta, shifted), (u, f, x, weight), atol=1e-7)

    def test_width_acts_on_front_and_back_separately(self):
        p = np.array([[.8, 11., .8], [-.8, 11., .8], [.8, 11., -.8], [.8, 33., .8]], dtype="f")
        proj = np.tile(np.eye(2, 3, dtype="f")[None], (len(p), 1, 1))
        matrix = design("torso", section("torso", p, self.rest), proj, np.zeros(40))
        self.assertEqual(matrix.shape, (8, KNOTS * 6 * 4))
        coefficients = np.zeros(matrix.shape[1])
        coefficients[:KNOTS] = 1
        shifts = (matrix @ coefficients).reshape(-1, 2)
        self.assertGreater(shifts[0, 0], 0)
        self.assertAlmostEqual(shifts[0, 0], -shifts[1, 0])
        np.testing.assert_array_equal(shifts[2:], 0)
        np.testing.assert_array_equal(shifts[:, 1], 0)

    def test_limits_and_probe(self):
        for name, (terms, _) in PROFILES.items():
            np.testing.assert_array_equal(factors([5.] * 40, terms), factors([500.] * 40, terms))
            shape = np.zeros((len(terms) + 1, 2, KNOTS, 3))
            code = shader(name, self.palette, shape, self.source)
            self.assertEqual(code.count(self.source), 1)
            self.assertNotIn("Sample(", code)
            self.assertIn("move*support", code)
            with self.assertRaises(ValueError):
                shader(name, self.palette, shape, "")
            shape[0, 1, 0, 1] = np.inf
            with self.assertRaises(ValueError):
                shader(name, self.palette, shape, self.source)


if __name__ == "__main__":
    unittest.main()
