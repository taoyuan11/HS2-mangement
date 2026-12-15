"""Measure four static maker views on the foreground union using the project SSIM gate."""

import argparse
import hashlib
import json
import math
import re
import runpy
from pathlib import Path

import numpy as np
from PIL import Image

metrics = runpy.run_path(str(Path(__file__).with_name("Compare-UnityVisual.py")))


def check_cameras(game, preview):
    if game.get("PortraitOnly", False) != preview.get("PortraitOnly", False):
        raise ValueError("Different portrait and full-outfit camera sets")
    for key in ("CardHash", "Width", "Height", "Frames", "Motion"):
        if game[key] != preview[key]:
            raise ValueError(f"Different {key}")
    if game.get("Time", 0) != preview.get("Time", 0):
        raise ValueError("Different motion sample time")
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


def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest().upper()


def check_package(reference, package, card_hash):
    """Match the current package against the files actually copied into the reference sandbox."""
    mods = package / "mods"
    if not mods.is_dir() or (package / "abdata").exists() or (package / "HoneySelect2.exe").exists():
        raise ValueError("Expected an independent card package with a mods directory")
    if not any(digest(p) == card_hash.upper() for p in package.rglob("*.png") if p.is_file()):
        raise ValueError("Reference card not found in the supplied package")
    recorded = json.loads((reference / "package.json").read_text("utf-8-sig"))["mods"]
    expected = {m["path"].replace("\\", "/").casefold(): m["sha256"].upper() for m in recorded}
    files = [p for p in mods.rglob("*.zipmod") if p.is_file()]
    current = {p.relative_to(package).as_posix().casefold(): digest(p) for p in files}
    if not current or len(expected) != len(recorded) or len(current) != len(files) or current != expected:
        raise ValueError("The zipmod paths or hashes differ from the game reference")
    log = (reference / "unity.log").read_text("utf-8-sig", errors="replace")
    counts = re.findall(r"Sideloader\]\s+Successfully loaded (\d+) mods out of (\d+) archives", log)
    if not counts or tuple(map(int, counts[-1])) != (len(current), len(current)):
        raise ValueError("The game did not confirm loading the complete set of zipmods")
    return {"verifiedMods": len(current), "manifestSha256": digest(reference / "package.json")}


def measure_view(fixture, view, first, second, *, observer=None):
    """Use identical foreground, resolution and non-empty checks for every pair of renders."""
    a, b, ba, bb = [
        metrics["pixels"](root, prefix + view + suffix + ".png")
        for suffix in ("", "-background")
        for root, prefix in (first, second)
    ]
    distances = []
    for rgb, background in ((a, ba), (b, bb)):
        if (fixture["Width"], fixture["Height"]) not in ((1280, 720), (1920, 1080), (3840, 2160)) or (
            rgb.shape != (fixture["Height"], fixture["Width"], 3) or background.shape != rgb.shape
        ):
            raise ValueError(f"Invalid resolution in {view}")
        distance = metrics["foreground_distance"](rgb, background)
        if (distance > 4).sum() < 5000:
            raise ValueError(f"Missing or empty character in {view}")
        distances.append(distance)
    return metrics["measures"](a, b, ba, bb, distances=distances, observer=observer)


def compare(reference, actual, card_package=None):
    fixture, candidate = [json.loads((root / "fixture.json").read_text("utf-8-sig")) for root in (reference, actual)]
    if reference.resolve() == actual.resolve():
        raise ValueError("Expected distinct render directories")
    scope = json.loads((actual / "scope.json").read_text("utf-8-sig"))
    # The renderer retains the original fixture, so check the actual clip in scope.json too.
    expected = fixture["Motion"]
    if scope["builtin"] and expected == "Idle_00":
        expected = "idle"
    if scope["motion"] != expected:
        raise ValueError("Different character motion")
    result = {"card": fixture["CardHash"], "width": fixture["Width"], "height": fixture["Height"],
              "maxCameraError": check_cameras(fixture, candidate), "cameraSource": scope.get("cameraSource", "fixture"),
              "views": {}, "sha256": {}}
    if fixture.get("PortraitOnly"):
        result["portraitOnly"] = True
    if card_package is not None:
        if not scope["builtin"]:
            raise ValueError("The package comparison requires an independent preview")
        result["package"] = check_package(reference, card_package, fixture["CardHash"])
    for view in ("front", "side", "back", "face"):
        measures, mask, error = measure_view(fixture, view, (reference, ""), (actual, ""))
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
    parser.add_argument("--card-package", type=Path, help="Verify the card and companion zipmods against the game run")
    args = parser.parse_args()
    raise SystemExit(0 if compare(args.reference, args.actual, args.card_package)["passed"] else 1)
