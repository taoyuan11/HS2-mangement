"""Small synthetic checks for the offline surface fit, with optional native kernel tests."""

import os
import unittest
from pathlib import Path

import numpy as np

from maker_surface import GROUPS, SCALES, Kernels, bind_design, factors, palette_inputs, shader_probe
from maker_tune import reserved_families


class SurfaceTests(unittest.TestCase):
    def test_group_split_is_independent_of_card_order(self):
        values = ["A", "B", "C", "D", "A", "E", "F", "G", "H"]
        held = reserved_families(values, 9)
        self.assertEqual(held, reserved_families(reversed(values), 9))
        self.assertEqual(len(held), 2)
        with self.assertRaises(ValueError):
            reserved_families(["A", "A", "B"], 9)

    def test_slider_bound_and_joint_order(self):
        rig = {"body": [0.] * 40, "palette": [
            {"name": name, "rest": [x, 0, 0], "linear": np.eye(3)} for x, name in enumerate(("b", "a"))]}
        rest, _, body = palette_inputs(rig, ["a", "b"])
        self.assertEqual(rest[:, 0].tolist(), [1, 0])
        body[0], body[9], body[18] = -2, 2, .18
        np.testing.assert_allclose(factors(body, GROUPS["torso"][1]), [1, -1.5, 0], atol=1e-5)
        np.testing.assert_allclose(factors(body, GROUPS["head"][1]), [1, -1.5, 1.5], atol=1e-5)
        np.testing.assert_allclose(factors(body, GROUPS["legs"][1]), [1, -1.5], atol=1e-5)
        with self.assertRaises(ValueError):
            palette_inputs(rig, ["unknown"])

    def test_renderer_local_joints_keep_independent_bind_poses(self):
        def joint(name, p):
            return {"name": name, "rest": [p, 0, 0], "linear": np.eye(3) * p}

        rig = {"body": [.5] * 40, "palette": [joint("base", 1)],
               "secondary": [joint("Secondary_Hair_0", 2), joint("Secondary_Skirt_1", 3)]}
        rest, linear, _ = palette_inputs(rig, ["Secondary_Skirt_1", "base", "Secondary_Hair_0"])
        self.assertEqual(rest[:, 0].tolist(), [3, 1, 2])
        self.assertEqual(linear[:, 2, 2].tolist(), [3, 1, 2])
        self.assertEqual(len(rig["palette"]), 1)
        rig["secondary"].append(joint("base", 5))
        with self.assertRaises(ValueError):
            palette_inputs(rig, ["base"])

    def test_bind_jacobian_matches_world_motion(self):
        rows = np.zeros((1, 20), "f")
        rows[0, 7:10] = [.4, -.29, .26]
        rows[0, 12:14] = [.42, .58]
        rows[0, 16:18] = [1, 0]
        rng = np.random.default_rng(888)
        rest = rng.normal(size=(2, 3))
        linear = rng.normal(size=(2, 3, 3))
        jac = rng.normal(size=(1, 2, 3))
        mapping = bind_design(rows, jac, np.array([1, 0]), rest, linear, [1, -.5], 2)
        x = rng.normal(size=(2, 2, 9))
        shift = (x[0] - .5 * x[1]) * SCALES
        motion = np.zeros(3)
        skin = np.zeros((3, 3))
        for j, index in enumerate((1, 0)):
            off = rows[0, 7:10] - rest[index]
            skin += linear[index] * rows[0, 12 + j]
            delta = shift[j, :3] + off * shift[j, 3:6] + np.cross(shift[j, 6:], off)
            motion += delta * rows[0, 12 + j]
        np.testing.assert_allclose(mapping @ x.ravel(), jac[0] @ skin @ motion, atol=1e-6)

    def test_reject_unsupported_candidate_and_use_runtime_sliders(self):
        result = {"groups": {"torso": {"proposeForRendering": False}}}
        with self.assertRaises(ValueError):
            shader_probe(result, "")
        joints, terms = GROUPS["neck"]
        result["palette"] = {joints[0]: 3}
        result["groups"]["neck"] = {"proposeForRendering": True, "parameters": {
            term: {joints[0]: [0.01] * 9} for term in terms}}
        source, params = shader_probe(result, "f.p = mul(float4(f.world, 1), vp);")
        self.assertEqual(params[0]["name"], "neck")
        self.assertIn("case 3:", source)
        self.assertIn("bodyValue[2].y", source)
        self.assertNotIn("case 0:", source)


@unittest.skipUnless(os.getenv("HS2_SURFACE_TEST_DLL"), "Set HS2_SURFACE_TEST_DLL for native patch tests")
class NativeSurfaceTests(unittest.TestCase):
    def test_spline_gradients(self):
        kernels = Kernels(Path(os.environ["HS2_SURFACE_TEST_DLL"]))
        rng = np.random.default_rng(13)
        field = rng.integers(0, 255, (128, 17, 17), dtype="u1")
        xy = rng.uniform(-5, 5, (len(field), 2))
        _, gradients = kernels.evaluate(field, xy)
        for axis in np.eye(2):
            delta = (kernels.evaluate(field, xy + .003 * axis)[0] -
                     kernels.evaluate(field, xy - .003 * axis)[0]) / .006
            np.testing.assert_allclose(delta, gradients @ axis, atol=1.5e-4)
        with self.assertRaises(ValueError):
            kernels.evaluate(field[:, :, :3], xy)
        with self.assertRaises(ValueError):
            kernels.evaluate(field, xy * np.nan)

    def test_patch_location_and_maximum(self):
        kernels = Kernels(Path(os.environ["HS2_SURFACE_TEST_DLL"]))
        rng = np.random.default_rng(441)
        image = rng.integers(0, 256, (67, 69), dtype="u1").astype("f")
        target = np.roll(image, (-3, 5), (0, 1))
        field = kernels.patches(image, target, np.array([[31, 33], [19, 27]]), 7)
        for scores in field:
            self.assertEqual(np.unravel_index(scores.argmax(), scores.shape), (4, 12))
            self.assertGreater(scores.max(), 250)
        with self.assertRaises(ValueError):
            kernels.patches(image, target, np.array([[-20, 2]]), 7)


if __name__ == "__main__":
    unittest.main()
