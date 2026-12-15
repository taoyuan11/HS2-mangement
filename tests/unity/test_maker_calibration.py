"""Synthetic, game-free tests for the comparison and candidate selection tools."""

import tempfile
import unittest
from pathlib import Path

import numpy as np
from skimage.metrics import structural_similarity

from maker_dataset import VIEWS, cases, digest, independent_cards, maker, read, write
from maker_diagnostics import BANDS, contours, estimate_offsets, labels, regions, render_plan
from maker_motion import camera_projection, design, sample_plan, solve
from maker_tune import METRICS, Space, distinct, generate, measurements, propose, rank, regression, sample_order, validate_identity


class ComparisonTests(unittest.TestCase):
    def test_union_includes_missing_and_extra_pixels_at_edges(self):
        rng = np.random.default_rng(67)
        a = np.zeros((47, 79, 3), dtype=np.uint8)
        b = np.zeros_like(a)
        bg = np.zeros_like(a)
        a[:30, :20] = rng.integers(0, 256, size=(30, 20, 3), dtype="u1")
        b[:28, :25] = rng.integers(0, 256, size=(28, 25, 3), dtype="u1")
        a[30, 30] = 4
        b[31, 31] = 5
        seen = []

        def observe(_a, _b, da, db, mask, error, crop, score):
            self.assertEqual(da.dtype, np.int16)
            self.assertTrue(np.array_equal(mask, (da > 4) | (db > 4)))
            part = np.zeros_like(da, dtype=np.uint8)
            part[:20, :20] = 4
            part[20:, :20] = 5
            seen.append(regions(part[crop], mask[crop], score, error[crop]))

        report, mask, error = maker["metrics"]["measures"](a, b, bg, bg, observer=observe)
        ref = structural_similarity(a, b, channel_axis=2, data_range=255, full=True)[1]
        expected = (a.max(2) > 4) | (b.max(2) > 4)
        self.assertTrue(np.array_equal(mask, expected))
        self.assertTrue(np.array_equal(error, abs(a.astype(int) - b.astype(int))))
        row = report["character"]
        self.assertAlmostEqual(row["ssim"], ref[mask].mean(), places=12)
        self.assertAlmostEqual(row["meanChannelError255"], error[mask].mean(), places=12)
        self.assertAlmostEqual(sum(v["loss"] for v in seen[0].values()), 1 - row["ssim"], places=12)

    def test_part_codes_and_empty_gate(self):
        pixels = np.array([[[255 * ((i >> bit) & 1) for bit in (2, 1, 0)] for i in range(8)] + [[255, 180, 0]]])
        self.assertEqual(labels(pixels).tolist(), [list(range(9))])
        bg = np.zeros((40, 40, 3), dtype="u1")
        exact = np.full_like(bg, 255)
        for a, b, passed in [(bg, bg, False), (exact, exact, True), (exact, exact - 3, False)]:
            row = maker["metrics"]["measures"](a, b, bg, bg)[0]["character"]
            self.assertEqual(row["numericPass"], passed)

    def test_known_world_displacement(self):
        left = np.zeros((20, 80), dtype=bool)
        left[:, 10:41] = True
        shifted = np.roll(left, 3, axis=1)
        self.assertEqual(contours(left, shifted)["dx"], -3)
        cameras, views = [], {}
        # 100 pixels/world unit. Front and back use opposite horizontal axes.
        for name, x, z, dx in (("front", 0, 5, -3), ("side", 5, 0, 7), ("back", 0, -5, 3)):
            cameras.append({"Position": {"x": x, "y": 0, "z": z}, "Target": dict(x=0, y=0, z=0),
                            "Name": name, "Fov": 90})
            views[name] = {"bands": {BANDS[0]: {"dx": dx, "rows": 120, "uncertainty": 1}}}
        fit = estimate_offsets({"Height": 1000, "Views": cameras}, views)[BANDS[0]]
        self.assertAlmostEqual(fit["x"], .03)
        self.assertAlmostEqual(fit["z"], .07)
        self.assertAlmostEqual(fit["rmsPixels"], 0)


class PairingTests(unittest.TestCase):
    def test_plan_only_forwards_card_and_camera(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "plan.json"
            render_plan([{"card": "test.png", "reference": "screens", "repeat": {}, "score": 0}], path)
            case = read(path)["cases"][0]
            self.assertEqual(case, {"card": "test.png", "fixture": str(Path("screens") / "fixture.json")})

    def test_filter_and_identity(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp).resolve()
            for folder in ("first", "second"):
                (root / folder / "mods").mkdir(parents=True)
                (root / folder / "test.png").write_bytes(b"test")
            (root / "second" / "abdata").mkdir()
            card = root / "first" / "test.png"
            self.assertEqual(list(independent_cards(root)), [(card, card.parent)])
            key = digest(card)
            manifest = {"cards": 1, "verifiedMods": 1, "cases": [{"hash": key, "card": str(card),
                        "package": str(card.parent), "reference": str(root), "portrait": False,
                        "verified": {"manifestSha256": "invalid"}}]}
            point = {"x": 0, "y": 0, "z": 1}
            write(root / "fixture.json", {
                "CardHash": key, "Frames": 48, "Motion": "Idle_00", "Width": 1920, "Height": 1080,
                "Near": .1, "Far": 100, "Views": [{"Name": v, "Position": point, "Target": dict(x=0, y=0, z=0),
                                                   "Fov": 35} for v in VIEWS]})
            write(root / "package.json", {"mods": []})
            row = manifest["cases"][0]
            row["referenceHashes"] = {"fixture.json": digest(root / "fixture.json")}
            row["verified"] = {"manifestSha256": digest(root / "package.json"), "verifiedMods": 1}
            path = root / "dataset.json"
            write(path, manifest)
            self.assertEqual(cases(path), manifest["cases"])
            card.write_bytes(b"other content")
            with self.assertRaises(ValueError):
                cases(path)
            card.write_bytes(b"test")
            manifest["cases"].append(row)
            manifest["cards"] = 2
            write(path, manifest)
            with self.assertRaises(ValueError):
                cases(path)


class MotionTests(unittest.TestCase):
    def test_camera_jacobian(self):
        position = {"x": -.6, "y": .8, "z": -3}
        camera = {"Position": position, "Target": dict.fromkeys("xyz", 0), "Fov": 27}
        size = [1920, 1080]
        points = np.array([[0., 0., 0.], [.2, .8, .4]])
        pixel, jacobian = camera_projection(points, camera, size)
        np.testing.assert_allclose(pixel[0], [960, 540])
        for k in range(3):
            offset = np.eye(3)[k] * .00001
            a, _ = camera_projection(points + offset, camera, size)
            b, _ = camera_projection(points - offset, camera, size)
            np.testing.assert_allclose((a - b) / .00002, jacobian[:, :, k], atol=.00001)
        with self.assertRaises(ValueError):
            camera_projection(np.array([[0, 0, -10]]), camera, size)
        with self.assertRaises(ValueError):
            sample_plan([], 1)

    def test_articulated_fit_with_outliers_and_holdout(self):
        rng = np.random.default_rng(238)
        count = 3600
        points = rng.normal(size=(count, 3))
        jac = rng.normal(size=(count, 2, 3)) * 70
        skin = rng.uniform(0, 1, size=count)
        centers = np.array([[[.5, .04, 0], [-.6, .01, .3]]])
        transform = rng.normal(size=(2, 9)) * .015
        shift = np.zeros_like(points)
        for k, w in enumerate((skin, 1 - skin)):
            p = points - centers[0, k]
            a, b, c = np.split(transform[k], 3)
            shift += (a + p * b + np.cross(c, p)) * w[:, None]
        delta = (jac @ shift[:, :, None])[:, :, 0]
        training = np.arange(count) < 3100
        labels = delta.copy()
        labels[~training] += rng.normal(size=(500, 2)) * 100
        labels[::17] += rng.normal(size=labels[::17].shape) * 40
        data = dict(point=points, card=np.zeros(count, "i"), jacobian=jac,
                    weights=np.stack([skin, 1 - skin], axis=1), joints=np.tile([0, 1], (count, 1)),
                    confidence=np.full(count, .9), count=np.full(count, count), delta=labels)
        matrix = design(data, centers)
        fit, _ = solve(data, matrix, training, .004)
        np.testing.assert_allclose(fit, transform, atol=.0003)
        prediction = (matrix @ fit.ravel()).reshape(-1, 2)[~training]
        self.assertLess(np.median(abs(prediction - delta[~training])), .03)


class SearchTests(unittest.TestCase):
    def test_shader_control_must_match_the_builtin_result(self):
        data = np.zeros((4, 3, len(METRICS)))
        data[:, 2] = .01
        np.testing.assert_array_equal(validate_identity(data), data[:, [0, 2]])
        data[2, 1, -1] += .001
        with self.assertRaisesRegex(ValueError, "anchorMae"):
            validate_identity(data)
        with self.assertRaisesRegex(ValueError, "Duplicate parameters"):
            Space([{"name": "light", "slot": 4, "range": [.6, 1.]},
                   {"name": "pigment", "slot": 4, "range": [0., .8]}])

    def test_space_and_adaptation(self):
        space = Space([{"name": "a", "slot": 6, "range": [-2, 2]},
                       {"name": "b", "bone": "head", "channel": "rz", "range": [-5, 5]},
                       {"name": "c", "light": True, "range": [.8, 1.2]}])
        point = space.encode([1, .25, .5])["variant"]
        self.assertEqual(point["parameters"], [0, 0, 0, 0, 0, 0, 2])
        self.assertEqual(point["bones"]["head"][5], -2.5)
        self.assertEqual(point["light"], 1)
        with self.assertRaises(ValueError):
            Space([{"name": "bad", "slot": 128, "range": [0, 1]}])
        design = generate(space, 36, 52)
        self.assertEqual(design, generate(space, 36, 52))
        x = np.array([row["point"] for row in design])
        target = np.array([.55, .27, .72])
        y = -np.sum((x - target) ** 2, 1)
        for method in ("least-squares", "bayes"):
            next_points = propose(x, y, 6, 7, method)
            self.assertEqual(next_points.shape, (6, 3))
            self.assertTrue(np.all((0 <= next_points) & (next_points <= 1)))
            self.assertLess(np.linalg.norm(next_points - target, axis=1).min(), .13)
        self.assertEqual(distinct([design[0], design[0], design[1]], [4, 5, 3], 2), design[:2])

    def test_representative_families(self):
        rows, records, family = [], {}, {}
        for i in range(20):
            key = str(i)
            rows.append({"hash": key, "portrait": i % 3 == 0})
            view = {"parts": {"hair": {"loss": i / 100.}}, "highContrast": {"iou": .9 - .01*i}}
            records[key] = {"views": {v: view for v in VIEWS}, "missing": i % 5 == 0, "unmatched": []}
            family[key] = i // 2
        order = sample_order(rows, records, family, ["hair"])
        self.assertEqual(len(order), 10)
        self.assertEqual({family[x["hash"]] for x in order}, set(range(10)))
        self.assertEqual({r["portrait"] for r in order[:5]}, {False, True})

    def test_single_family_cannot_carry_a_global_candidate(self):
        base = [.65, 15, .9, .83, .55, 24, .63, 16]
        data = np.tile(base, (12, 2, 1))
        groups = np.repeat([0, 1, 2], 4)
        holdout = groups != 0
        data[groups == 1, 1] += [.07, -2, .01, 0, .1, -1, .06, -1.5]
        data[groups != 1, 1] += [-.005, .2, 0, 0, 0, 0, 0, 0]
        result = regression(data, holdout, groups)
        self.assertEqual(result["selected"], 0)
        self.assertLess(result["reports"][0]["stability"]["worstLeaveOneOutSsimGain"], 0)
        data[groups != 1, 1] = base
        self.assertEqual(regression(data, holdout, groups)["selected"], 1)
        with self.assertRaises(ValueError):
            regression(data, np.arange(len(data)) % 2 == 1, groups)
        with self.assertRaises(ValueError):
            regression(data, np.ones(12, bool), groups)

    def test_regression_guard_and_absolute_gate(self):
        base = [.63, 21, .82, .75, .4, 25, .6, 22]
        data = np.tile(base, (12, 3, 1))
        data[:, 1] += [.01, -1, .002, .001, .002, -.1, .01, -.8]
        data[:, 2] += [.08, -.3, .015, .01, .02, -.5, .02, -.3]
        data[-4:, 2, 1] += .4
        holdout = np.arange(12) >= 8
        self.assertEqual(rank(data).argmax(), 1)
        report = regression(data, holdout)
        self.assertEqual(report["selected"], 1)
        self.assertFalse(report["numericPass"])
        diluted = data.copy()
        diluted[:, 1, 6] -= .011
        self.assertEqual(regression(diluted, holdout)["selected"], 0)
        data[:, 1, 4] -= .003
        self.assertEqual(regression(data, holdout)["selected"], 0)
        data[:, 1] = [1, 0, 1, 1, 1, 0, 1, 0]
        self.assertTrue(regression(data, holdout)["numericPass"])
        data[-1, 1, 0] = .989
        self.assertFalse(regression(data, holdout)["numericPass"])
        with self.assertRaises(ValueError):
            regression(data, np.zeros(12, bool))
        with self.assertRaises(ValueError):
            measurements([[{}]], 4)


if __name__ == "__main__":
    unittest.main()
