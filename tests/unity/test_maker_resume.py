"""Resume only verified raw non-final measurements, with identical candidates and views."""
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import numpy as np

from maker_dataset import read, write
from maker_tune import VIEWS, resources, trial


class SearchResumeTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.key = "D" * 64
        self.items = [{"hash": self.key, "card": "card.png", "reference": "ref", "verified": {"verifiedMods": 1}}]
        self.variants = [{"variant": {"parameters": [.75]}}]
        self.program = {"source": "local.hlsl", "entries": ["PS"]}
        self.renderer = self.root / "runner.exe"
        self.renderer.write_bytes(b"synthetic")

    def render(self, cmd, check):
        self.assertTrue(check)
        plan, output = read(Path(cmd[-2])), Path(cmd[-1])
        values = [{"ssim": s, "mae": 16., "iou": .81, "solidIou": .73,
                   "anchor": {"ssim": .6, "mae": 19., "contrast": {"reference": 12., "preview": 9., "mae": 4.}},
                   "core": {"ssim": .4, "mae": 27.}}
                  for s in [.51, .51, .54]]
        write(output / (self.key + ".json"), {
            "hash": self.key, "mods": 1, "divide": plan["divide"], "loadSeconds": .8, "cacheHit": True,
            "views": {v: values for v in plan["views"]}})

    def stage(self, directory, previous=None, label="screen", divide=2):
        return trial(self.renderer, self.root, self.root / directory, label, self.items, self.variants,
                     self.program, divide=divide, neutral=[], previous=previous)

    @patch("maker_tune.subprocess.run")
    def test_recompute_ignores_saved_rankings_and_never_reuses_regression(self, run):
        run.side_effect = self.render
        old = self.root / "first"
        before = self.stage("first")
        report = old / "screen-scores.json"
        saved = read(report)
        saved["candidates"][0]["score"] = -999.
        write(report, saved)
        after = self.stage("second", old)
        self.assertEqual(run.call_count, 1)
        for a, b in zip(before, after):
            np.testing.assert_array_equal(a, b)
        info = read(self.root / "second" / report.name)
        self.assertTrue(info["reused"] and info["neutralChecked"])
        self.assertEqual(info["frames"], len(VIEWS) * 3)
        self.assertEqual(info["renderedFrames"], 0)
        self.stage("first", None, "regression", 1)
        self.stage("second", old, "regression", 1)
        self.assertEqual(run.call_count, 3)

    @patch("maker_tune.subprocess.run")
    def test_modified_measurement_or_changed_plan_refused(self, run):
        run.side_effect = self.render
        old = self.root / "first"
        self.stage("first")
        with self.assertRaisesRegex(ValueError, "plan"):
            self.stage("other-size", old, divide=1)
        result = old / "screen" / (self.key + ".json")
        result.write_bytes(result.read_bytes() + b" ")
        with self.assertRaisesRegex(ValueError, "result"):
            self.stage("second", old)
        self.assertEqual(run.call_count, 1)

    def test_resource_identity_is_relative_to_trial_program(self):
        folder = self.root / "Resources" / "Standalone"
        folder.mkdir(parents=True)
        (folder / "character.hsm").write_bytes(b"mesh")
        before = resources(self.renderer)
        self.assertEqual(set(before), {"Resources/Standalone/character.hsm"})
        (folder / "character.hsm").write_bytes(b"new mesh")
        self.assertNotEqual(before, resources(self.renderer))


if __name__ == "__main__":
    unittest.main()
