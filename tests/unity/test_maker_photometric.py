"""Check dense material gradients against finite differences and the scoring formula."""

import unittest

import numpy as np

from maker_photometric import derivatives, exposure_features, normal_equations, response


class PhotometricTests(unittest.TestCase):
    def test_derivative_on_foreground_edges_and_frame_boundary(self):
        from skimage.metrics import structural_similarity

        rng = np.random.default_rng(64)
        a, b = rng.uniform(2, 240, (2, 24, 26, 3))
        w = rng.uniform(size=b.shape[:2])
        w[9:17, 3:19] = 0
        cost, gradient, coarse, fine = derivatives(a, b, w)
        _, mapping = structural_similarity(a, b, channel_axis=2, data_range=255, full=True)
        self.assertAlmostEqual(cost, float((w[:, :, None] * (1 - mapping)).sum()), places=8)
        direction = rng.normal(size=b.shape)
        direction[:3] *= 4
        direction[:, -2:] *= 4
        step = .0003
        plus = derivatives(a, b + step * direction, w)[0]
        minus = derivatives(a, b - step * direction, w)[0]
        self.assertAlmostEqual((plus - minus) / (2 * step), float((gradient * direction).sum()), places=7)
        self.assertTrue(np.all(coarse >= 0) and np.all(fine >= 0))

    def test_neutral_and_invalid_inputs(self):
        image = np.full((13, 15, 3), 106, np.uint8)
        weights = np.ones(image.shape[:2], np.float32)
        result = exposure_features(image, image, weights)
        self.assertEqual(result.shape, (5, 5, 5))
        np.testing.assert_allclose(result[:, :, :2], 0, atol=.0002)
        with self.assertRaises(ValueError):
            derivatives(image, image[1:], weights)
        with self.assertRaises(ValueError):
            derivatives(image, image, -weights)
        with self.assertRaises(ValueError):
            exposure_features(image, image, weights, stride=4)

    def test_sparse_grid_has_no_cross_edge_or_gap_penalty(self):
        grid = np.ones((3, 4, 5))
        xy = np.array([[3, 0], [0, 1], [3, 2], [0, 2]])
        basis = np.array([[5, 1], [2, 1], [4, 1], [3, 1]], float)
        gradient, h = normal_equations(grid, xy, basis, .5)
        np.testing.assert_allclose(gradient[:, 0], basis.sum(0) * .5)
        np.testing.assert_allclose(h[0], basis.T @ basis * .5)
        np.testing.assert_allclose(h[2], [[.22, 0], [0, 0]])
        self.assertGreaterEqual(np.linalg.eigvalsh(h).min(), -1.e-10)
        with self.assertRaises(ValueError):
            normal_equations(grid, xy[[1, 2, 3, 1]], basis)
        with self.assertRaises(ValueError):
            normal_equations(grid, xy + 1, basis)

    def test_damped_response_and_conditional_selection(self):
        rng = np.random.default_rng(342)
        grid = rng.uniform(size=(3, 4, 5))
        xy = np.argwhere(np.ones((4, 3)))
        basis = rng.normal(size=(12, 7))
        g, h = normal_equations(grid, xy, basis)
        target = g[:, 0] + .3 * g[:, 1]
        matrix = h[0] + .3 * h[1] + 2 * h[2] + .05 * np.eye(7)
        optimum = response(g, h, .05, .3, 2)
        np.testing.assert_allclose(matrix @ optimum, -target)
        last = 0
        for size in range(1, 8):
            proposal = response(g, h, .05, .3, 2, count=size)
            energy = proposal @ (target + .5 * matrix @ proposal)
            self.assertLess(energy, last)
            self.assertEqual(np.count_nonzero(proposal), size)
            last = energy
        with self.assertRaises(ValueError):
            response(g, h, .05, .3, 2, count=8)
