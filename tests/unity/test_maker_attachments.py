"""Check signed outline fitting, mirrored attachments, and cache consistency."""

import unittest

import numpy as np

from maker_attachments import features, outline_loss, sample


class AttachmentTests(unittest.TestCase):
    def setUp(self):
        names = ["cf_J_Head", "N_Head", "cf_J_ArmUp00_L", "cf_J_ArmUp00_R", "N_Back"]
        self.rig = {"palette": [{"name": name, "rest": [0, 0, 0], "linear": np.eye(3)} for name in names],
                    "body": np.ones(40)}
        rows = np.zeros((6, 20), "f")
        rows[:, 2] = 4
        rows[:, 7] = [0, 1, 2.4, 3.7, 5, 7]
        rows[:, 8] = .49
        rows[:, 12] = 1
        rows[:, 16] = 1
        self.data = {"rows": rows, "names": np.array(names), "rest": np.zeros((5, 3)),
                     "linear": np.tile(np.eye(3), (5, 1, 1)), "body": np.ones(40),
                     "jac": np.tile(np.eye(2, 3), (6, 1, 1)), "weight": np.ones(6),
                     "normals": np.tile([1., 0.], (6, 1)), "confidence": np.ones(6), "delta": np.arange(6.)}

    def test_gradient_ignores_heldout_distances(self):
        rng = np.random.default_rng(48)
        x, axis = rng.normal(size=(2, 30))
        matrix = rng.normal(size=(80, 30))
        delta = rng.normal(size=80)
        w = np.ones(80)
        w[::3] = 0
        cost, gradient = outline_loss(x, matrix, delta, w, .1)
        delta[::3] = 1.e6
        self.assertAlmostEqual(cost, outline_loss(x, matrix, delta, w, .1)[0])
        a = outline_loss(x + axis * 1.e-5, matrix, delta, w, .1)[0]
        b = outline_loss(x - axis * 1.e-5, matrix, delta, w, .1)[0]
        self.assertAlmostEqual((a - b) / 2.e-5, axis @ gradient, places=8)

    def test_head_fade_and_outline_projection(self):
        args = self.data, self.rig, "fringe", 100, None
        m, _, ids = sample(*args)
        line, _, delta = sample(*args, outline=True)
        np.testing.assert_array_equal(ids, [0, 1, 2, 3])
        np.testing.assert_array_equal(delta, ids)
        np.testing.assert_allclose(m[::2].toarray(), line.toarray(), atol=1.e-7)
        np.testing.assert_allclose(line.toarray()[:, 0], [.027, .027, .027, .0135], atol=1.e-6)
        self.assertIsNone(sample(self.data, self.rig, "crown", 100, None))

    def test_head_accessory_excludes_hair_and_uses_skull_origin(self):
        self.assertIsNone(sample(self.data, self.rig, "pins", 100, None))
        self.rig["palette"][1]["rest"] = [0, 15, 0]
        self.data["rest"][1, 1] = 15
        self.data["rows"][:, 2] = 6
        matrix, _, ids = sample(self.data, self.rig, "pins", 100, None)
        np.testing.assert_array_equal(ids, [0, 1, 2, 3])
        np.testing.assert_allclose(matrix.toarray()[::2, 0], [.029, .029, .029, .0145], atol=1.e-6)
        self.assertIsNone(sample(self.data, self.rig, "fringe", 100, None))
        self.assertIsNone(sample(self.data, self.rig, "crown", 100, None))

    def test_both_arms_influence_one_position(self):
        r = self.data["rows"]
        r[:, 2] = 6
        r[:, 7] = 4
        r[:, 16:18] = [2, 3]
        r[:, 12:14] = [.25, .75]
        matrix, _, _ = sample(self.data, self.rig, "ribbons", 100, None)
        m = matrix.toarray()
        np.testing.assert_allclose(m[::2, 0], -.075, atol=1.e-6)
        np.testing.assert_allclose(m[1::2, 1], .17, atol=1.e-6)
        self.assertGreater(m[0, 3], 0)
        self.assertLess(m[1, 4], 0)
        distant = np.array([[1.e8, 1.e7, -1.e8]])
        self.assertLess(np.abs(features(distant, True)).max(), 2)

    def test_reject_invalid_or_mismatched_inputs(self):
        self.data["rows"][0, 16] = -.1
        with self.assertRaises(ValueError):
            sample(self.data, self.rig, "fringe", 100, None)
        self.data["rows"][0, 16] = 1
        self.rig["body"][0] = .6
        with self.assertRaises(ValueError):
            sample(self.data, self.rig, "fringe", 100, None)
