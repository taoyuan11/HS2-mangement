"""Numerical checks for the sparse multi-slider joint fit."""

import unittest

import numpy as np
from scipy import sparse

from maker_joint_fit import (CENTERS, GROUPS, SLIDERS, SPREAD, channel_mask, projection,
                             sample_view, slider_matrix, sparsity, symmetry)
from maker_surface import shader_probe


class JointFitTests(unittest.TestCase):
    def test_sparse_projection_and_adjoint_equal_dense_product(self):
        rng = np.random.default_rng(17)
        sliders = slider_matrix(CENTERS + rng.normal(size=(3, len(CENTERS))), (0, 9, 18))
        self.assertTrue(np.all(sliders[:, 0] == 1))
        self.assertLessEqual(np.abs(sliders[:, 1:]).max(), 1.551)
        mirror = symmetry("lower")
        blocks = [sparse.csr_matrix(rng.normal(size=(n, len(mirror)))) for n in (16, 22, 10)]
        geometry = sparse.block_diag(blocks, format="csr")
        mat = projection(geometry, sliders, mirror)
        dense = geometry @ np.kron(sliders, mirror)
        x, y = rng.normal(size=mat.shape[1]), rng.normal(size=mat.shape[0])
        np.testing.assert_allclose(mat @ x, dense @ x, atol=2e-6)
        np.testing.assert_allclose(mat.T @ y, dense.T @ y, atol=2e-6)
        self.assertAlmostEqual(y @ (mat @ x), x @ (mat.T @ y), places=8)

    def test_projection_enforces_slider_locality_in_both_passes(self):
        for group, names in GROUPS.items():
            mask, mirror = channel_mask(group), symmetry(group)
            terms = (-1, *SLIDERS[group])
            self.assertEqual(mask.shape, (len(terms), len(names) * 9))
            self.assertTrue(np.all(mask[:2]))
            if group == "spine":
                np.testing.assert_array_equal(mask[terms.index(18), ::9], [0, 1, 0, 0])
            else:
                self.assertNotIn(18, terms)
            rng = np.random.default_rng(12)
            sliders = rng.normal(size=(2, len(terms)))
            geometry = sparse.eye(2 * len(mirror), format="csr")
            mat = projection(geometry, sliders, mirror, mask)
            reference = np.kron(sliders, mirror) * mask.ravel()
            x, y = rng.normal(size=mat.shape[1]), rng.normal(size=mat.shape[0])
            np.testing.assert_allclose(mat @ x, reference @ x, atol=2e-6)
            np.testing.assert_allclose(mat.T @ y, reference.T @ y, atol=2e-6)

    def test_mirror_and_sparsity_gradient(self):
        mirror = symmetry("upper")
        np.testing.assert_array_equal(mirror[27:36, :9].diagonal(), [-1, 1, 1, 1, 1, 1, 1, -1, -1])
        rng = np.random.default_rng(3)
        x = rng.normal(size=108)
        x[:54] = 0
        axis = rng.normal(size=x.size)
        cost, grad = sparsity(x, 54)
        self.assertGreater(cost, 0)
        numeric = (sparsity(x + 1e-5 * axis, 54)[0] - sparsity(x - 1e-5 * axis, 54)[0]) / 2e-5
        self.assertAlmostEqual(numeric, axis @ grad, places=9)

    def test_distance_fade_and_input_validation(self):
        rows = np.zeros((4, 20), "f")
        rows[:, 7] = [0, 2.8, (2.8 + 5.15) / 2, 5.16]
        rows[:, 12] = 1
        data = {"rows": rows, "names": np.array(["cf_J_Head"]), "jac": np.tile(np.eye(2, 3), (4, 1, 1)),
                "rest": np.zeros((1, 3)), "linear": np.eye(3)[None], "weight": np.ones(4)}
        matrix, _, _ = sample_view(data, "head", 4, None)
        np.testing.assert_allclose(matrix[::2, 0].toarray().ravel(), [.034, .034, .017, 0], atol=1e-6)
        rows[0, 16] = -.5
        with self.assertRaises(ValueError):
            sample_view(data, "head", 4, None)
        with self.assertRaises(ValueError):
            slider_matrix([CENTERS, SPREAD * np.nan], [0, 1, 2])

    def test_probe_has_only_shared_terms_with_limits(self):
        joint = "cf_J_Head"
        terms = ["bias", "body18"]
        record = {"terms": terms, "proposeForRendering": True, "parameters": {
            name: {joint: [.003] * 9} for name in terms}}
        result = {"jointCorrection": True, "terms": {"body18": [18, .2, 1 / .58, 1.55]},
                  "palette": {joint: 4}, "groups": {"head": record}}
        shader, spec = shader_probe(result, "f.p = mul(float4(f.world, 1), vp);")
        self.assertEqual([row["name"] for row in spec], ["head"])
        self.assertIn("case 4:", shader)
        self.assertIn("bodyValue[4].z", shader)
        self.assertIn("smoothstep(2.8, 5.15", shader)
        self.assertIn("clamp(rate * tilt", shader)
        self.assertNotIn("settings.y", shader)


if __name__ == "__main__":
    unittest.main()
