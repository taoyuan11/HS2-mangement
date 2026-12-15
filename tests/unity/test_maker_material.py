"""Synthetic format checks for sparse material diagnostics."""
import tempfile
import unittest
from pathlib import Path

import numpy as np
from PIL import Image

from maker_material import NAMES, SOURCE, VIEWS, plan, read, shader, verify, write


class MaterialTests(unittest.TestCase):
    def test_probe_plan_keeps_game_pixels_out_of_shader_inputs(self):
        with tempfile.TemporaryDirectory() as root:
            folder = Path(root) / "new"
            plan([{"hash": "A" * 64, "card": "local.png", "reference": "compare",
                   "referenceHashes": {"front.png": "hidden"}}], folder, SOURCE, 3)
            job = read(folder / "plan.json")
            self.assertEqual(job["layers"], list(NAMES))
            self.assertEqual(job["variants"][0], {"useShader": False})
            self.assertEqual(len(job["variants"]), len(NAMES))
            self.assertEqual(set(job["cases"][0]), {"hash", "card", "reference"})
            self.assertNotIn("compare", (folder / "material.hlsl").read_text("utf8"))
            with self.assertRaises(ValueError):
                shader("no anchors")
            with self.assertRaises(ValueError):
                plan([], folder, SOURCE, 1)

    def test_grid_and_baseline(self):
        with tempfile.TemporaryDirectory() as root:
            folder = Path(root)
            key = "F" * 64
            (folder / key).mkdir()
            item = {"hash": key, "size": [16, 14]}
            grid = {"width": 6, "height": 5, "step": 3, "layers": len(NAMES)}
            write(folder / f"{key}.json", {"hash": key, "probes": {v: grid for v in VIEWS}, "views": {}})
            rgb = np.arange(16 * 14 * 3, dtype="u1").reshape(14, 16, 3)
            for view in VIEWS:
                Image.fromarray(rgb).save(folder / key / f"{view}.png")
                for i in range(len(NAMES)):
                    rgb[::3, ::3].tofile(folder / key / f"{view}-{i}.rgb")
            record = verify(item, folder, folder, 3)
            self.assertEqual(record["pixels"], 4 * 6 * 5)
            with self.assertRaises(ValueError):
                verify(item, folder, folder, 2)
            last = folder / key / f"face-{len(NAMES) - 1}.rgb"
            last.write_bytes(b"\0")
            with self.assertRaises(ValueError):
                verify(item, folder, folder, 3)
            rgb[::3, ::3].tofile(last)
            rgb[::3, ::3, ::-1].tofile(folder / key / "front-0.rgb")
            with self.assertRaises(ValueError):
                verify(item, folder, folder, 3)


if __name__ == "__main__":
    unittest.main()
