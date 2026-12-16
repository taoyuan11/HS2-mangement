"""Check common reprojection, confidence weighting and emission for guided hair fitting."""

import unittest

import numpy as np

from maker_guided import features, guidance, sample, shader_probe, sliders


class GuidedTests(unittest.TestCase):
    def setUp(self):
        names = ["cf_J_Head", "N_hair_Root", "N_Head"]
        self.rig = {"palette": [{"name": n, "rest": [0, 0, 0], "linear": np.eye(3)} for n in names],
                    "body": np.full(40, .5), "face": np.full(88, .5)}
        rows = np.zeros((7, 20), "f")
        rows[:, 2] = 4
        rows[:, 7] = [0, 1, 1, 1, 3.5, 4.7, 2]
        rows[:, 8] = .49
        rows[:, 12] = 1
        rows[:, 16] = 1
        rows[2, 12:14] = [.6, .4]
        rows[2, 16:18] = [1, 2]
        rows[-1, 2] = 6
        jac = np.tile(np.eye(2, 3, dtype="f"), (7, 1, 1)) * 224
        self.data = {"rows": rows, "names": np.array(names), "rest": np.zeros((3, 3)),
                     "linear": np.tile(np.eye(3), (3, 1, 1)), "body": np.full(40, .5),
                     "jac": jac, "jacobian": jac, "weight": np.ones(7), "confidence": np.ones(7),
                     "normals": np.tile([1., 0.], (7, 1)), "delta": np.ones((7, 2))}

    def test_resolution_invariance_and_head_fade(self):
        args = self.data, self.rig, "roots", 99, None
        patch, _, idx = sample(*args, "patch")
        flow, _, delta = sample(*args, "motion")
        np.testing.assert_array_equal(idx, np.arange(5))
        np.testing.assert_allclose(patch[::2].toarray()[:, 0], np.array([1, 1, .6, 1, .5])*.027*224, atol=1.e-6)
        np.testing.assert_allclose(flow.toarray(), patch.toarray()*.5)
        np.testing.assert_allclose(delta, .5)
        self.data["jacobian"] = self.data["jac"]*.25
        self.data["delta"] *= .25
        other, _, scaled = sample(*args, "motion")
        np.testing.assert_allclose(other.toarray(), flow.toarray())
        np.testing.assert_allclose(scaled, delta)
        self.data["delta"] = self.data["delta"][:, 0]
        edge, _, _ = sample(*args, "outline")
        np.testing.assert_allclose(edge.toarray(), patch[::2].toarray())
        self.assertIsNone(sample(self.data, self.rig, "mounted", 99, None, "patch"))

    def test_zero_confidence_and_directional_derivative(self):
        rng = np.random.default_rng(214)
        x, axis = rng.normal(size=(2, 17))
        matrix = rng.normal(size=(44, 17))
        target = rng.normal(size=(22, 2))
        w = np.ones(22)
        w[1::2] = 0
        cost, grad = guidance(x, matrix, target, w, .072)
        target[1::2] = 1.e6
        self.assertAlmostEqual(cost, guidance(x, matrix, target, w, .072)[0])
        a = guidance(x+axis*1.e-5, matrix, target, w, .072)[0]
        b = guidance(x-axis*1.e-5, matrix, target, w, .072)[0]
        self.assertAlmostEqual((a-b)/2.e-5, axis @ grad, places=8)

    def test_inputs_and_bounds(self):
        self.assertLess(np.abs(features(np.array([[1.e6, -1.e6, 1.e6]]))).max(), 1.9)
        base = sliders([self.rig], "roots")
        self.assertEqual(base.shape, (1, 6))
        for i in (10, 11, 18, 31):
            rig = dict(self.rig, body=list(self.rig["body"]))
            rig["body"][i] += .5
            np.testing.assert_array_equal(sliders([rig], "roots"), base)
        self.data["rows"][0, 16] = -.2
        with self.assertRaises(ValueError):
            sample(self.data, self.rig, "roots", 10, None, "patch")
        self.rig["face"][0] = np.nan
        with self.assertRaises(ValueError):
            sliders([self.rig], "roots")

    def test_probe_requires_agreement_and_uses_palette(self):
        record = {"proposeForRendering": False, "coefficients": np.ones((3, 12, 3)),
                  "body": [9], "face": [1]}
        result = {"palette": {"cf_J_Head": 4, "N_hair_Root": 17}, "groups": {"roots": record},
                  "filteredOnly": True}
        marker = "f.p = mul(float4(f.world, 1), vp);"
        with self.assertRaises(ValueError):
            shader_probe(result, marker)
        record["proposeForRendering"] = True
        text, params = shader_probe(result, marker)
        self.assertEqual(len(params), 1)
        for k in ("bodyValue[2].y", "faceValue[0].y", "jointRest[4]", "uint4(17", "strandResponse.x", marker):
            self.assertIn(k, text)


if __name__ == "__main__":
    unittest.main()
