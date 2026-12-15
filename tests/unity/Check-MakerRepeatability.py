"""Measure game repeatability separately from the independent viewer's score."""

import argparse
import json
import runpy
from pathlib import Path

maker = runpy.run_path(str(Path(__file__).with_name("Compare-Maker.py")))


def check(reference, card_package=None):
    fixture = json.loads((reference / "fixture.json").read_text("utf-8-sig"))
    maker["check_cameras"](fixture, fixture)
    if not fixture.get("FixedShaderTime") or not fixture.get("ContinuousViews"):
        raise ValueError("Use a fixed time and continuous capture with -RepeatViews")
    result = {
        "card": fixture["CardHash"],
        "width": fixture["Width"],
        "height": fixture["Height"],
        "portraitOnly": fixture.get("PortraitOnly", False),
        "views": {},
        "sha256": {"fixture.json": maker["digest"](reference / "fixture.json")},
    }
    if card_package is not None:
        result["package"] = maker["check_package"](reference, card_package, fixture["CardHash"])
    for camera in fixture["Views"]:
        view = camera["Name"]
        measures, _, _ = maker["measure_view"](fixture, view, (reference, ""), (reference, "repeat-"))
        result["views"][view] = measures["character"]
        for prefix in ("", "repeat-"):
            for suffix in ("", "-background"):
                name = prefix + view + suffix + ".png"
                result["sha256"][name] = maker["digest"](reference / name)
    result["minimum"] = min(v["ssim"] for v in result["views"].values())
    result["passed"] = all(v["numericPass"] for v in result["views"].values())
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference", type=Path, help="Game capture directory containing both passes")
    parser.add_argument("--card-package", type=Path)
    args = parser.parse_args()
    report = check(args.reference, args.card_package)
    (args.reference / "repeatability.json").write_text(json.dumps(report, indent=2), "utf-8")
    for name, values in report["views"].items():
        print(name, f'{values["ssim"] * 100:.4f}%', f'MAE {values["meanChannelError255"]:.4f}')
    raise SystemExit(0 if report["passed"] else 1)
