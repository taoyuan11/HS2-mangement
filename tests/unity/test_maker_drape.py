"""Test the slot geometry model, bind-space projection, and its trial shader."""

import unittest

import numpy as np

from maker_drape import NAMES, envelope, parameters, probe_shader, sample, surface_field


class DrapeTests(unittest.TestCase):
    def setUp(self):
        names = ["cf_J_Hips", "cf_J_Head"]
        self.rig = {"palette": [{"name": name, "rest": [0, 0, 0], "linear": np.eye(3)} for name in names],
                    "body": np.ones(40)}
        self.meshes = [{"role": role, "slot": slot, "slotBounds": [-5., -8., -4., 5., 2., 2.]}
                       for role, slot in [("clothes", 1), ("hair", 1), ("clothes", 1), ("clothes", 0)]]
        rows = np.zeros((12, 20), "f")
        rows[:, 2] = 5
        rows[:, 3] = np.arange(12) % 4
        rows[:, 7:10] = [4.8, -4.5, -3]
        rows[:, 12] = 1
        self.data = {"rows": rows, "names": np.array(names), "rest": np.zeros((2, 3)),
                     "linear": np.tile(np.eye(3), (2, 1, 1)), "body": np.ones(40),
                     "jac": np.tile(np.eye(2, 3), (12, 1, 1)), "weight": np.ones(12),
                     "normals": np.tile([0., -1.], (12, 1)), "confidence": np.ones(12), "delta": np.arange(12.)}

    def test_coincident_layers_share_parameters(self):
        _, terms = parameters(self.rig, self.meshes, "skirt")
        self.assertEqual(terms.shape, (8,))
        self.assertAlmostEqual(terms[0], 1)
        self.assertAlmostEqual(terms[5], 0)
        self.assertIsNone(parameters(self.rig, self.meshes, "hem"))
        self.meshes[2]["slotBounds"][0] = -4
        with self.assertRaises(ValueError):
            parameters(self.rig, self.meshes, "skirt")
        with self.assertRaises(ValueError):
            envelope([1, 2, 3, 0, 2, 1], np.zeros(3), False)

    def test_waist_and_outliers(self):
        p = np.array([[0., .1, -1.], [1., -5., 0], [5., -5., 0], [8.e4, 1.e4, -7.e4]])
        a = surface_field(p, False)
        np.testing.assert_equal(a[0], 0)
        self.assertGreater(a[2, 0], a[1, 0])
        self.assertLess(abs(a).max(), 3)
        self.assertEqual(surface_field(p, True)[3, 0], 0.)

    def test_hair_filter_and_accessory_mount(self):
        self.data["names"] = np.array(["cf_J_Hips", "cf_J_Head"])
        self.data["rows"][:, 2:4] = [4, 1]
        self.data["rows"][:, 7:10] = [1., .7, -.42]
        self.data["rows"][:, 16] = 1
        args = (self.data, self.rig, self.meshes, "front", 18, np.random.default_rng(12))
        self.assertIsNone(sample(*args))
        self.meshes[1]["parameters"] = {"IndependentLocks": 1}
        self.assertEqual(len(sample(*args)[1]), 12)
        self.meshes[1]["parameters"]["IndependentOrnament"] = 1
        self.assertIsNone(sample(*args))
        self.meshes[1]["role"] = "accessory"
        del self.meshes[1]["parameters"]["IndependentOrnament"]
        self.assertIsNone(sample(*args))

    def test_only_supported_proposals_become_shader_inputs(self):
        source = "float4 bindMin, bindMax;\nf.p = mul(float4(f.world, 1), vp);"
        coeff = np.zeros((8, 15, 3))
        coeff[0, 0, 2] = -.015
        record = {"terms": list(NAMES), "proposeForRendering": True, "coeff": coeff}
        result = {"palette": {"cf_J_Hips": 0}, "groups": {"skirt": [record, {**record, "proposeForRendering": False}]}}
        shader, slots = probe_shader(result, source)
        self.assertEqual([p["name"] for p in slots], ["skirt0"])
        self.assertIn("bindMin.w == 1", shader)
        self.assertIn("-0.015000", shader)
        self.assertNotIn("influence[0].y", shader)
        with self.assertRaises(ValueError):
            probe_shader(result, "wrong source")
        coeff[0, 0, 0] = np.nan
        with self.assertRaises(ValueError):
            probe_shader(result, source)

    def test_projected_slope_and_sign(self):
        args = (self.data, self.rig, self.meshes, "skirt", 50, np.random.default_rng(45))
        a, _, indices = sample(*args)
        np.testing.assert_equal(indices, np.arange(0, 12, 2))
        b, _, target = sample(*args, outline=True)
        np.testing.assert_allclose(b.toarray(), -a.toarray()[1::2])
        np.testing.assert_equal(target, indices)
        self.assertGreater(a[0, 0], 0)
        self.assertLess(b[0, 1], 0)
        self.data["rows"][0, 12] = -.5
        with self.assertRaises(ValueError):
            sample(*args)
