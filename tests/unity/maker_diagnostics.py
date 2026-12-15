"""Attribute full-resolution maker SSIM loss to visible parts without registering either image."""

import argparse
import csv
import math
import re
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np
from PIL import Image
from scipy import ndimage

from maker_dataset import IMAGES, VIEWS, cases, digest, maker, read, write

PARTS = ("background", "head", "eyes", "body", "hair", "clothes", "accessory", "makeup", "mixed", "gap")
BANDS = ("crown", "shoulder", "torso", "hip", "thigh", "calf", "foot")
BORDERS = (0, 0.16, 0.26, 0.39, 0.53, 0.71, 0.9, 1.0)


def render_plan(items, output):
    # Do not send comparison images, logs or scores to the standalone application.
    write(output, {"parts": True, "cases": [
        {"card": c["card"], "fixture": str(Path(c["reference"]) / "fixture.json")} for c in items
    ]})


def labels(image):
    """Use exactly the same RGB bit order and edge thresholds as IndependentFrame::MeasureParts."""
    label = np.zeros(image.shape[:2], dtype=np.uint8)
    mixed = np.zeros_like(label, dtype=bool)
    for index in range(3):
        channel = image[:, :, index]
        label |= (channel >= 230).astype(np.uint8) << (2 - index)
        mixed |= (channel > 112) & (channel < 230)
    label[mixed] = 8
    return label


def shape(a, b):
    count, size = int(a.sum()), int(b.sum())
    overlap = int(np.count_nonzero(a & b))
    return {
        "iou": overlap / max(1, count + size - overlap),
        "areaBias": size / max(1, count) - 1,
        "reference": count,
        "preview": size,
    }


def largest_gap(missing, origin):
    blobs, n = ndimage.label(missing)
    if n == 0:
        return {"pixels": 0}
    sizes = np.bincount(blobs.ravel())
    main = sizes[1:].argmax() + 1
    y, x = np.nonzero(blobs == main)
    return {"pixels": int(sizes[main]), "box": [
        int(x.min() + origin[0]), int(y.min() + origin[1]), int(x.max() + 1 + origin[0]), int(y.max() + 1 + origin[1])
    ]}


def contours(a, b):
    """Signed outline differences in pixels. Reject isolated rows and use medians to suppress loose strands."""
    both = (a.sum(axis=1) > 9) & (b.sum(axis=1) > 9)
    if both.sum() < 7:
        return {}
    def edges(mask):
        return mask.argmax(axis=1)[both], mask.shape[1] - 1 - mask[:, ::-1].argmax(axis=1)[both]
    l1, r1 = edges(a)
    l2, r2 = edges(b)
    dx = ((l1 - l2) + (r1 - r2)) * 0.5
    width = (r1 - l1 + 1) / (r2 - l2 + 1)
    return {"dx": float(np.median(dx)), "widthRatio": float(np.median(width)),
            "uncertainty": float(np.median(abs(dx - np.median(dx)))), "rows": int(both.sum())}


def regions(part, mask, score, error):
    """Shares sum to 1 - SSIM. A small region with a low score cannot dominate by itself."""
    ids = part[mask]
    counts = np.bincount(ids, minlength=len(PARTS))
    loss = np.bincount(ids, weights=1 - score[mask], minlength=len(PARTS))
    mae = np.bincount(ids, weights=error[mask].mean(axis=1), minlength=len(PARTS))
    return {name: {"pixels": int(n), "ssim": 1 - loss[k] / n, "mae": mae[k] / n, "loss": loss[k] / len(ids)}
            for k, (n, name) in enumerate(zip(counts, PARTS)) if n > 0}


def contrast_map(image):
    """Seven-pixel sample deviation, pooled across RGB as in the native rolling scorer."""
    if image.ndim != 3 or image.shape[2] != 3 or image.dtype != np.uint8:
        raise ValueError("Expected an RGB8 image")
    squared = np.zeros(image.shape[:2], dtype=np.int64)
    # Rounding both rolling sums to integers avoids cancellation in nearly flat areas.
    def total(values):
        return np.rint(ndimage.uniform_filter(values, size=7, mode="reflect") * 49).astype(np.int64)

    for channel in image.transpose(2, 0, 1):
        values = channel.astype(float)
        squared += 49 * total(values * values) - total(values) ** 2
    return np.sqrt(squared / (3 * 49 * 48))


def analyze(part_path, full, da, db, mask, error, crop, score, detail=None):
    with Image.open(part_path) as image:
        if image.size != mask.shape[::-1]:
            raise ValueError(f"Part map dimensions differ: {part_path}")
        parts = labels(np.asarray(image.convert("RGB"))[crop])
    if not parts.any():
        raise ValueError(f"Empty part map: {part_path}")
    a, b = da[crop], db[crop]
    # A high-contrast residual with no predicted mesh may be a missing asset, a shifted silhouette or an effect.
    # We cannot infer the game's semantic labels from one RGB image.
    core_a, core_b = a > 35, b > 35
    gap = (parts == 0) & core_a
    parts[gap] = 9
    # Keep two additional reference-only masks. Changing bloom or opacity cannot change their denominators.
    def fixed(region):
        if not region.any():
            return None
        row = {"pixels": int(region.sum()), "ssim": float(score[region].mean()),
               "mae": float(error[crop][region].mean())}
        if detail is not None:
            ref, preview = (d[region] for d in detail)
            row["contrast"] = {"reference": float(ref.mean()), "preview": float(preview.mean()),
                               "mae": float(np.abs(ref - preview).mean())}
        return row

    info = {"anchor": fixed(a > 4), "core": fixed(core_a),
            "outline": shape(a > 4, b > 4), "highContrast": shape(core_a, core_b),
            "strongContrast": shape(a > 55, b > 55),
            "gap": largest_gap(gap, (crop[1].start, crop[0].start)),
            "parts": regions(parts, mask[crop], score, error[crop])}
    rows = np.flatnonzero(core_a.any(axis=1))
    if len(rows) and full:
        top, height = rows[0], rows[-1] + 1 - rows[0]
        bands = {}
        for name, lo, hi in zip(BANDS, BORDERS, BORDERS[1:]):
            section = slice(top + int(lo * height), top + int(hi * height))
            bands[name] = {**shape(core_a[section], core_b[section]), **contours(core_a[section], core_b[section])}
        info["bands"] = bands
    return info


def estimate_offsets(fixture, views):
    """Fit horizontal corrections on three full-length cameras in world units. These are search seeds only."""
    proposals = {}
    for band in BANDS:
        rows, target, weights = [], [], []
        for camera in fixture["Views"]:
            info = views[camera["Name"]].get("bands", {}).get(band, {})
            if "dx" not in info:
                continue
            eye, look = (np.array([camera[key][axis] for axis in "xyz"]) for key in ("Position", "Target"))
            lateral = np.array([look[2] - eye[2], eye[0] - look[0]])
            depth = np.linalg.norm(eye - look)
            if min(depth, np.linalg.norm(lateral)) < 1e-5:
                continue
            px = fixture["Height"] / (2 * depth * math.tan(math.radians(camera["Fov"]) / 2))
            rows.append(lateral / np.linalg.norm(lateral) * px)
            weights.append(math.sqrt(info["rows"]) / (2 + info["uncertainty"]))
            target.append(info["dx"])
        if len(rows) < 2:
            continue
        w = np.array(weights)
        offset, _, rank, _ = np.linalg.lstsq(w[:, None] * rows, w * target, rcond=None)
        if rank == 2:
            residual = np.array(rows) @ offset - target
            proposals[band] = {"x": float(offset[0]), "z": float(offset[1]),
                               "rmsPixels": float(np.sqrt(np.mean(residual ** 2)))}
    return proposals


def issues(views, has_missing):
    hints = []
    front, side, back = (views[v]["highContrast"] for v in VIEWS[:3])
    if side["areaBias"] - front["areaBias"] > 0.08:
        hints.append("depth-or-layering")
    if any(v["outline"]["areaBias"] * v["strongContrast"]["areaBias"] < 0 and
           abs(v["outline"]["areaBias"] - v["strongContrast"]["areaBias"]) > 0.08 for v in views.values()):
        hints.append("check-bloom-and-opacity-before-scaling")
    if front["areaBias"] * back["areaBias"] < 0 and abs(front["areaBias"] - back["areaBias"]) > 0.08:
        hints.append("pose-or-asymmetric-geometry")
    if any(v["gap"]["pixels"] > v["outline"]["reference"] * 0.012 for v in views.values()):
        hints.append("missing-asset" if has_missing else "local-gap-or-occlusion")
    if any(v["highContrast"]["iou"] > 0.86 and v["meanChannelError255"] > 12 for v in views.values()):
        hints.append("shading-or-color")
    if any(v["parts"].get("hair", {}).get("loss", 0) > 0.12 for v in views.values()):
        hints.append("hair-shape-or-binding")
    if any(v["highContrast"]["iou"] > 0.8 and v["parts"].get("eyes", {}).get("ssim", 1) < 0.65
           for v in views.values()):
        hints.append("facial-landmarks")
    return hints


def evaluate(item, renders, verify_mods=True):
    ref, actual = Path(item["reference"]), renders / item["hash"]
    if ref.resolve() == actual.resolve() or digest(Path(item["card"])) != item["hash"]:
        raise ValueError(f"Incorrect card or preview directory: {actual}")
    if verify_mods and maker["check_package"](ref, Path(item["package"]), item["hash"]) != item["verified"]:
        raise ValueError(f"Changed mod package: {item['package']}")
    for name in ("fixture.json", *IMAGES):
        if digest(ref / name) != item["referenceHashes"][name]:
            raise ValueError(f"Changed reference: {ref / name}")
    a, b = read(ref / "fixture.json"), read(actual / "fixture.json")
    camera_error = maker["check_cameras"](a, b)
    scope = read(actual / "scope.json")
    if not (scope["builtin"] and scope["partMasks"] and scope["cameraSource"] == "fixture") or (
        scope["motion"] != ("idle" if a["Motion"] == "Idle_00" else a["Motion"]) or a["CardHash"] != item["hash"]
    ):
        raise ValueError(f"Different motion, card, camera source or non-independent preview: {actual}")
    missing = set()
    unmatched = []
    for line in scope["diagnostics"]:
        match = re.search(r"(?:Missing (?:asset bundle|MOD asset):|缺少 MOD ·)\s*(.+)", line)
        if match:
            missing.add(match[1].casefold())
        if "没有对应的内置模型" in line or "没有匹配模型" in line:
            unmatched.append(line)
    views = {}
    for view in VIEWS:
        data = {}
        def observe(rgb_a, rgb_b, da, db, mask, error, crop, score):
            full = not item["portrait"] and view != "face"
            contrast = (contrast_map(rgb_a[crop]), contrast_map(rgb_b[crop]))
            data.update(analyze(actual / f"{view}-parts.png", full, da, db, mask, error, crop, score, contrast))

        metrics, _, _ = maker["measure_view"](a, view, (ref, ""), (actual, ""), observer=observe)
        views[view] = {**metrics["character"], **data}
    return {
        "hash": item["hash"], "portrait": item["portrait"], "name": Path(item["package"]).name,
        "cameraError": camera_error, "views": views, "missing": sorted(missing), "unmatched": unmatched,
        "offsets": estimate_offsets(a, views), "hints": issues(views, bool(missing or unmatched)),
        "previewHashes": {name: digest(actual / name)
                          for name in ("fixture.json", "scope.json", *IMAGES, *(f"{v}-parts.png" for v in VIEWS))},
        "referenceHashes": item["referenceHashes"], "verified": item["verified"], "repeat": item.get("repeat", {}),
    }


def aggregate(records):
    groups, missing, causes, offsets = (defaultdict(list) for _ in range(4))
    for rec in records:
        group = "portrait" if rec["portrait"] else "full"
        for v, values in rec["views"].items():
            for key in ("all", group, group + "/" + v):
                groups[key].append(values)
        for name in set(rec["missing"]):
            missing[name].append(rec["hash"])
        for hint in rec["hints"]:
            causes[hint].append(rec["hash"])
        for band, fit in rec["offsets"].items():
            if fit["rmsPixels"] <= 12:
                offsets[band].append(fit)

    def summary(rows):
        loss = {part: sum(r["parts"].get(part, {}).get("loss", 0) for r in rows) / len(rows) for part in PARTS}
        return {
            "views": len(rows), "passed": sum(r["numericPass"] for r in rows),
            "ssim": float(np.mean([r["ssim"] for r in rows])),
            "minimum": min(r["ssim"] for r in rows),
            "mae": float(np.mean([r["meanChannelError255"] for r in rows])),
            "fixedForeground": {
                name: {key: float(np.mean([r[name][key] for r in rows])) for key in ("ssim", "mae")}
                for name in ("anchor", "core") if all(r.get(name) for r in rows)
            },
            "localContrast": {
                name: {k: float(np.mean([r[name]["contrast"][k] for r in rows]))
                       for k in ("reference", "preview", "mae")}
                for name in ("anchor", "core") if all((r.get(name) or {}).get("contrast") for r in rows)
            },
            "iou": float(np.mean([r["outline"]["iou"] for r in rows])),
            "areaBias": float(np.mean([r["outline"]["areaBias"] for r in rows])),
            "coreBias": float(np.mean([r["highContrast"]["areaBias"] for r in rows])),
            "loss": dict(sorted(loss.items(), key=lambda row: -row[1])),
        }

    def bounds(values):
        # Prefer a shared adjustment that brackets zero. Outliers from large accessories do not set the bounds.
        center = float(np.median(values))
        margin = max(0.012, float(np.median(np.abs(np.asarray(values) - center))) * 1.4826)
        return [max(-0.25, min(0.0, center - margin)), min(0.25, max(0.0, center + margin))]

    return {
        "cards": len(records), "maxCameraError": max(r["cameraError"] for r in records),
        "verifiedMods": sum(r["verified"]["verifiedMods"] for r in records),
        "groups": {key: summary(rows) for key, rows in groups.items()},
        "repeatFailures": {r["hash"]: [v for v, s in r["repeat"].items() if not s["numericPass"]]
                           for r in records if any(not s["numericPass"] for s in r["repeat"].values())},
        "missingCards": sum(bool(r["missing"]) for r in records),
        "unmatchedCards": sum(bool(r["unmatched"]) for r in records),
        "reviewCards": sum(bool(r["missing"] or r["unmatched"]) for r in records),
        "byAsset": dict(sorted(missing.items(), key=lambda row: (-len(row[1]), row[0]))),
        "hints": dict(causes),
        "searchRanges": {k: {axis: bounds([row[axis] for row in rows]) for axis in "xz"}
                         for k, rows in offsets.items() if len(rows) >= 4},
    }


def check(items, renders, output, jobs):
    archive = read(renders / "archive.json")["cards"]
    actual = {row["hash"]: row for row in archive}
    if len(archive) != len(items) or actual.keys() != {i["hash"] for i in items}:
        raise ValueError("Different or incomplete batch")
    for item in items:
        row = actual[item["hash"]]
        if row["directory"] != item["hash"] or row["mods"] != item["verified"]["verifiedMods"]:
            raise ValueError(f"Incorrect folder or zipmod count: {row}")
    def one(item):
        record = evaluate(item, renders)
        write(output / (item["hash"] + ".json"), record)
        return record

    with ThreadPoolExecutor(max_workers=jobs) as pool:
        results = list(pool.map(one, items))
    summary = aggregate(results)
    with (output / "views.csv").open("w", encoding="utf-8-sig", newline="") as f:
        csv_out = csv.writer(f)
        csv_out.writerow(["hash", "group", "view", "ssim", "mae", "iou", "areaBias", "coreBias", "pass", "mainLoss"])
        for rec in results:
            for v, val in rec["views"].items():
                csv_out.writerow([rec["hash"], "portrait" if rec["portrait"] else "full", v, val["ssim"],
                                  val["meanChannelError255"], val["outline"]["iou"], val["outline"]["areaBias"],
                                  val["highContrast"]["areaBias"], val["numericPass"],
                                  max(val["parts"], key=lambda k: val["parts"][k]["loss"])])
    write(output / "summary.json", summary)
    return summary


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("dataset", type=Path)
    cli.add_argument("output", type=Path)
    cli.add_argument("--renders", type=Path, help="Full batch folder. If omitted, write a render plan instead.")
    cli.add_argument("--jobs", type=int, default=2)
    args = cli.parse_args()
    items = cases(args.dataset)
    if not args.renders:
        render_plan(items, args.output)
    else:
        result = check(items, args.renders, args.output, args.jobs)
        total = result["groups"]["all"]
        print(f'{total["passed"]}/{total["views"]} pass, SSIM {total["ssim"]:.6f}, MAE {total["mae"]:.4f}')
        raise SystemExit(0 if total["passed"] == total["views"] else 1)
