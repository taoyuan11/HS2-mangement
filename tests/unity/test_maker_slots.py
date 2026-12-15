"""Check slot attribution independently from image loading and rendering."""

import unittest

import numpy as np

from maker_slots import attribute, summarize, zone


class TestSlots(unittest.TestCase):
    @staticmethod
    def inputs():
        meta = {"step": 2, "meshes": [{"slot": 12, "role": "accessory", "mount": "N_Hitai"},
                                       {"slot": 5, "role": "accessory"}],
                "joints": [{"name": "N_hair_Root"}, {"name": "cf_J_Hand_L"}]}
        rows = np.zeros((4, 20))
        rows[:, 2:4] = [[6, 0], [4, 1], [4, 1], [6, 0]]
        rows[:, 12:14] = [[.2, .8], [.51, .49], [.91, .09], [1, 0]]
        rows[:, 17] = 1
        xy = np.array([[2, 2], [4, 2], [6, 2], [6, 4]])
        parts = np.zeros((7, 8), np.uint8)
        parts[2, 2:7:2] = [6, 4, 4]
        parts[4, 6] = 8
        a = np.zeros((*parts.shape, 3), np.uint8)
        b = a.copy()
        a[2, 2], b[2, 4], a[2, 6], b[2, 6] = 200, 60, 120, 100
        mask = np.zeros_like(parts, bool)
        mask[2:5, 2:6] = mask[2, 6] = mask[4, 6] = True
        crop = (slice(1, 6), slice(1, 8))
        score = np.zeros((5, 7))
        score[1, 1:6:2] = [.2, .7, .8]
        return (meta, rows, xy, parts, a, b, a[:, :, 0], b[:, :, 0], mask,
                np.abs(a.astype(int) - b), crop, score)

    def test_excludes_mixed_layers_and_uses_cropped_map(self):
        args = self.inputs()
        data = attribute(*args)
        self.assertEqual(data["matched"], 3)
        self.assertAlmostEqual(data["estimatedLoss"], 1.3 * 4 / args[8].sum())
        a, b = data["meshes"]
        self.assertEqual((a["mountSource"], a["joint"], a["zone"]), ("slot", "cf_J_Hand_L", "head"))
        self.assertEqual((a["missingCore"], a["previewMinusReference"]), (1, [-200.] * 3))
        self.assertEqual((b["mountSource"], b["part"], b["zone"]), ("weights", "hair", "head"))
        self.assertAlmostEqual(b["jointShare"], .71)
        self.assertAlmostEqual(b["ssim"], .75)
        self.assertEqual((b["mae"], b["extraCore"], b["sharedCore"]), (40, .5, .5))
        self.assertEqual(zone("N_Arm_L"), "arm")

    def test_groups_different_accessory_slots_by_zone(self):
        data = attribute(*self.inputs())
        copy = {**data["meshes"][0], "slot": 4}
        result = summarize([{"hash": "a", "views": {"side": data}},
                            {"hash": "b", "views": {"face": {"meshes": [copy]}}}])
        self.assertEqual(len(result), 2)
        self.assertEqual((result[0]["cards"], result[0]["views"]), (2, 2))
        self.assertAlmostEqual(result[0]["estimatedLoss"], copy["estimatedLoss"])
        self.assertAlmostEqual(result[1]["estimatedLoss"], data["meshes"][1]["estimatedLoss"] / 2)

    def test_rejects_fractional_ids_and_duplicate_pixels(self):
        args = self.inputs()
        args[1][0, 3] = .5
        with self.assertRaises(ValueError):
            attribute(*args)
        args = self.inputs()
        args[2][2] = args[2][1]
        with self.assertRaises(ValueError):
            attribute(*args)
