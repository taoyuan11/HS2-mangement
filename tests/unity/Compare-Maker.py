"""Measure four static maker views on the foreground union using the project SSIM gate."""

import argparse
import hashlib
import json
import math
import runpy
from pathlib import Path

import numpy as np
from PIL import Image

metrics = runpy.run_path(str(Path(__file__).with_name("Compare-UnityVisual.py")))


def check_cameras(game, preview):
    for key in ("CardHash", "Width", "Height", "Frames", "Motion"):
        if game[key] != preview[key]:
            raise ValueError(f"Different {key}")
    errors = [abs(game[key] - preview[key]) for key in ("Near", "Far")]
    for data in (game, preview):
        if [v["Name"] for v in data["Views"]] != ["front", "side", "back", "face"]:
            raise ValueError("Unexpected or incomplete camera set")
    for a, b in zip(game["Views"], preview["Views"]):
        errors.append(abs(a["Fov"] - b["Fov"]))
        for key in ("Position", "Target"):
            errors.extend(abs(a[key][axis] - b[key][axis]) for axis in "xyz")
    # Unity serializes single precision values. Never register, move or resize either frame.
    if any(not math.isfinite(delta) or delta > 0.00001 for delta in errors):
        raise ValueError(f"Different cameras (max discrepancy {max(errors)})")
    return max(errors)


def compare(reference, actual):
    fixture, candidate = [json.loads((root / "fixture.json").read_text("utf-8-sig")) for root in (reference, actual)]
    if reference.resolve() == actual.resolve():
        raise ValueError("Expected distinct render directories")
    scope = json.loads((actual / "scope.json").read_text("utf-8-sig"))
    if not scope["builtin"] and scope["motion"] != fixture["Motion"]:
        raise ValueError("Different character motion")
    result = {"card": fixture["CardHash"], "width": fixture["Width"], "height": fixture["Height"],
              "maxCameraError": check_cameras(fixture, candidate), "cameraSource": scope.get("cameraSource", "fixture"),
              "views": {}, "sha256": {}}
    for view in ("front", "side", "back", "face"):
        a, b, ba, bb = [
            metrics["pixels"](root, view + suffix + ".png")
            for suffix in ("", "-background")
            for root in (reference, actual)
        ]
        for rgb, background in ((a, ba), (b, bb)):
            if (fixture["Width"], fixture["Height"]) not in ((1280, 720), (1920, 1080), (3840, 2160)) or (
                rgb.shape != (fixture["Height"], fixture["Width"], 3) or background.shape != rgb.shape
            ):
                raise ValueError(f"Invalid resolution in {view}")
            if (np.abs(rgb.astype(float) - background).max(axis=2) > 4).sum() < 5000:
                raise ValueError(f"Missing or empty character in {view}")
        measures, mask, error = metrics["measures"](a, b, ba, bb)
        for side, root in (("game", reference), ("preview", actual)):
            for suffix in ("", "-background"):
                name = view + suffix + ".png"
                result["sha256"][side + "/" + name] = hashlib.sha256((root / name).read_bytes()).hexdigest()
        values = measures["character"]
        result["views"][view] = values
        print(view, f'{values["ssim"] * 100:.4f}%', f'MAE {values["meanChannelError255"]:.4f}')
        diff = np.where(mask[:, :, None], np.minimum(error * 4, 255), 0).astype(np.uint8)
        Image.fromarray(diff).save(actual / f"{view}-difference.png")
    result["minimum"] = min(v["ssim"] for v in result["views"].values())
    result["passed"] = all(v["numericPass"] for v in result["views"].values())
    (actual / "metrics.json").write_text(json.dumps(result, indent=2), "utf-8")
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference", type=Path)
    parser.add_argument("actual", type=Path)
    args = parser.parse_args()
    raise SystemExit(0 if compare(args.reference, args.actual)["passed"] else 1)
