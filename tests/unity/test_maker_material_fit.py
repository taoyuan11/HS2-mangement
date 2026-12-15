"""Numerical checks for shared lighting fits, independent of real cards and GPU drivers."""
import unittest
from argparse import Namespace

import numpy as np

from maker_material_fit import (NAMES, SOURCE, SURFACES, basis, experiment, fit,
                                linear, residual, sparse_response)


class MaterialFitTests(unittest.TestCase):
    def test_local_loss_gradient_with_clipped_colour_and_texture(self):
        rng = np.random.default_rng(184)
        target = rng.uniform(0, 1, (4, 9, 3))
        estimate = rng.uniform(-.16, 1.22, target.shape)
        weights = np.array([.16, .51, .33, 0.])
        loss, grad = residual(target, estimate, weights, 1.15, .73)
        self.assertGreater(loss, 0.)
        np.testing.assert_equal(grad[-1], 0.)
        eps = .000001
        for i in np.ndindex(grad.shape):
            plus, minus = estimate.copy(), estimate.copy()
            plus[i] += eps
            minus[i] -= eps
            left, right = (residual(target, a, weights, 1.15, .73)[0] for a in (plus, minus))
            self.assertAlmostEqual(grad[i], (left - right) / (2 * eps), places=7)
        # Flat dark patches are valid inputs.
        flat = np.full_like(target, .01)
        loss, grad = residual(flat, flat, weights, 0., 0.)
        self.assertAlmostEqual(loss, 0.)
        np.testing.assert_allclose(grad, 0., atol=1.e-12)

    def test_compact_fit_recovers_axes(self):
        rng = np.random.default_rng(441)
        x, _ = np.linalg.qr(rng.normal(size=(96, 12)))
        target = x[:, (7, 11)] @ np.array([[1., .5, 0.], [0., -.33, 1.]])
        response = sparse_response(x, target, 2, strength=1.e-12)
        np.testing.assert_allclose(x @ response, target, atol=1.e-9)
        np.testing.assert_array_equal(np.flatnonzero(np.any(response, axis=1)), [7, 11])
        for count in (0, 13):
            with self.assertRaises(ValueError):
                sparse_response(x, target, count)
        target[0, 0] = np.nan
        with self.assertRaises(ValueError):
            sparse_response(x, target, 2)

    def test_exposure_recovers_uniform_underlighting(self):
        data = {"reference": np.full((32, 9, 3), 148, "u1"),
                "preview": np.full((32, 9, 3), 128, "u1"),
                "layers": np.full((32, 9, len(NAMES), 3), 128, "u1"),
                "weight": np.ones(32, "f"), "valid": np.ones((32, 9), bool)}
        params = Namespace(terms=3, mae=1., contrast=.6, penalty=.0004)
        result = fit("head", [data], params)
        self.assertLess(result["surrogateAfter"], result["surrogateBefore"])
        self.assertTrue(0 < len(result["terms"]) <= 6)
        data["valid"][:] = False
        masked = fit("head", [data], params)
        self.assertEqual(masked["terms"], {})

    def test_feature_basis_and_shader_slots(self):
        np.testing.assert_allclose(linear(np.array([0, 10, 128, 255])),
                                   [0., .00303527, .2158605, 1.], atol=1.e-7)
        samples = np.random.default_rng(32).integers(0, 256, (120, len(NAMES), 3), dtype="u1")
        samples[0], samples[1] = 0, 255
        results = {}
        for role in SURFACES:
            names, columns, scale = basis(samples, role)
            self.assertEqual(columns.shape, (len(samples), len(set(names))))
            self.assertTrue(np.isfinite(columns).all() and (scale > 0.).all())
            results[role] = {"terms": {name: [.24, .17, -.38] for name in names}}
        shader, params = experiment(SOURCE.read_text("utf-8-sig"), results)
        self.assertEqual([p["slot"] for p in params], list(range(len(SURFACES))))
        self.assertEqual(shader.count("response *= evaluation["), len(SURFACES))
        self.assertIn("response *= evaluation[1].x", shader)
        self.assertEqual(shader.count("return float4(c, alpha);"), 1)
        with self.assertRaises(ValueError):
            experiment("", results)


if __name__ == "__main__":
    unittest.main()
