import unittest

import numpy as np
from scipy import sparse

import maker_outline as outline


class OutlineChecks(unittest.TestCase):
    def test_measure_signed_offsets_and_ignore_crop(self):
        def box(x0, x1):
            row = np.zeros((90, 145), dtype=np.uint8)
            row[:, x0:x1] = 135
            return row

        rows = np.indices((90, 145))[::-1].reshape(2, -1).T
        _, xy, normals, delta, evidence = outline.measure(
            box(31, 115), box(34, 110), box(34, 110), rows, False, 1)
        left = xy[:, 0] < 60
        self.assertGreater(len(xy), 45)
        self.assertTrue((xy[:, 1] > 5).all() and (xy[:, 1] < 85).all())
        self.assertTrue((evidence > .85).all())
        np.testing.assert_allclose(normals[left, 0], -1., atol=.01)
        np.testing.assert_allclose(delta[left], 3., atol=.01)
        np.testing.assert_allclose(delta[~left], 5., atol=.01)
        _, _, _, _, missing = outline.measure(
            box(0, 0), box(34, 110), box(34, 110), rows, True, 1)
        self.assertFalse(missing.any())

    def test_disagreeing_normal_has_no_weight(self):
        a = np.array([[2., 4.]])
        n = np.array([[1., 0.]])
        _, w = outline.match(a, n, a, -n, 27)
        self.assertEqual(w[0], 0)

    def test_fit_excludes_entire_families_and_robust_to_occlusions(self):
        shifts = np.full(100, .13)
        shifts[:4] = [-4., 8., -5., 7.]
        inputs = (sparse.csr_matrix(np.ones((100, 1))), shifts, np.full(100, 50.), np.ones(100),
                  ["train"] * 80 + ["hold"] * 20)
        a, score = outline.solve(inputs, {"hold"}, 1.e-5, 8)
        self.assertAlmostEqual(a[0], .13, places=3)
        self.assertTrue(score["proposeForRendering"])
        shifts[80:] *= -1
        b, score = outline.solve(inputs, {"hold"}, 1.e-5, 8)
        np.testing.assert_array_equal(a, b)
        self.assertLess(score["holdout"]["gainPixels"], 0)
        self.assertFalse(score["proposeForRendering"])
        with self.assertRaises(ValueError):
            outline.solve(inputs, set(), .1, 7)


if __name__ == "__main__":
    unittest.main()
