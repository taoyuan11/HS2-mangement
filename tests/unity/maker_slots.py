"""Rank visible independent mesh/slot residuals using the original full-resolution comparator.

The grid samples the nearest posed triangle of the displayed part. It cannot separate
transparent layers within that part, or assign gaps with no triangle to a missing mesh.
These estimates are diagnostics only and are never substituted for a parity score.
"""

import argparse
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np
from PIL import Image

from maker_dataset import IMAGES, VIEWS, cases, digest, maker, read, write
from maker_diagnostics import PARTS, labels
from maker_motion import load_surface


def zone(mount):
    name = mount.casefold()
    for key, words in (
        ("head", ("head", "face", "hair", "hitai", "ear", "eye", "nose", "mouth", "cheek", "chin", "jaw")),
        ("arm", ("arm", "hand", "finger", "sleeve", "wrist", "elbow")),
        ("leg", ("foot", "leg", "ankle", "thigh", "knee", "calf", "toe")),
        ("upper", ("neck", "shoulder", "chest", "bust", "breast", "back", "spine", "upperdrape")),
        ("waist", ("waist", "hips", "pelvis", "skirt")),
    ):
        if any(word in name for word in words):
            return key
    return "other"


def attribute(meta, rows, xy, parts, a, b, da, db, mask, error, crop, score):
    if (parts.shape != mask.shape or not 2 <= meta["step"] <= 32 or
            not np.equal(rows[:, 2:4], np.trunc(rows[:, 2:4])).all()):
        raise ValueError("Incompatible surface grid or part map")
    x, y = xy.T
    use = mask[y, x] & (parts[y, x] == rows[:, 2])
    x, y, samples = x[use], y[use], rows[use]
    if np.unique(y * mask.shape[1] + x).size != len(samples):
        raise ValueError("Duplicate visible mesh sample")
    local = score[y - (crop[0].start or 0), x - (crop[1].start or 0)]
    weight = meta["step"] ** 2 / int(mask.sum())
    rgb = np.subtract(b[y, x], a[y, x], dtype=np.float64)
    target, preview = da[y, x] > 35, db[y, x] > 35
    # Split by both mesh index and actual shader label. The card's declared role alone
    # does not tell whether an accessory is being drawn as hair or an ornament.
    keys = samples[:, 3].astype(int) * 8 + samples[:, 2].astype(int)
    keys, idx = np.unique(keys, return_inverse=True)
    idx = idx.ravel()
    sums = np.array([np.bincount(idx, weights=v, minlength=len(keys)) for v in (
        1 - local, error[y, x].mean(axis=1), target & ~preview, ~target & preview,
        target & preview, *rgb.T,
    )])
    count = np.bincount(idx)
    joints = np.zeros((len(keys), len(meta["joints"])))
    np.add.at(joints, (idx[:, None], samples[:, 16:20].astype(int)), samples[:, 12:16])
    result = []
    for k, key in enumerate(keys):
        mesh_id, label = divmod(int(key), 8)
        mesh = meta["meshes"][mesh_id]
        primary = meta["joints"][joints[k].argmax()]["name"]
        mount = mesh.get("mount", "") or primary
        averages = sums[:, k] / count[k]
        result.append({
            "mesh": mesh_id, "slot": mesh["slot"], "role": mesh["role"], "part": PARTS[label],
            "mount": mount, "mountSource": "slot" if mesh.get("mount") else "weights",
            "zone": zone(mount), "joint": primary, "jointShare": float(joints[k].max() / count[k]),
            "samples": int(count[k]), "estimatedLoss": float(weight * sums[0, k]),
            "ssim": float(1 - averages[0]), "mae": float(averages[1]),
            "missingCore": float(averages[2]), "extraCore": float(averages[3]),
            "sharedCore": float(averages[4]), "previewMinusReference": averages[5:].tolist(),
        })
    return {"meshes": sorted(result, key=lambda d: -d["estimatedLoss"]),
            "coverageEstimate": len(samples) * weight, "gridSites": len(rows),
            "matched": len(samples), "estimatedLoss": sum(d["estimatedLoss"] for d in result)}


def inspect(item, trials, renders):
    key = item["hash"]
    ref, preview, source = Path(item["reference"]), renders / key, trials / key
    report, fixture = read(trials / (key + ".json")), read(ref / "fixture.json")
    scope = read(preview / "scope.json")
    maker["check_cameras"](fixture, read(preview / "fixture.json"))
    if (not scope["builtin"] or not scope["partMasks"] or scope["cameraSource"] != "fixture"
            or scope["motion"] != "idle" or report["hash"] != key or report["divide"] != 1
            or set(report["surfaces"]) != set(VIEWS) or set(report["views"]) != set(VIEWS)
            or any(len(v) != 1 for v in report["views"].values())
            or [fixture["Width"], fixture["Height"]] != item["size"]):
        raise ValueError(f"Expected one matching full-resolution independent baseline for {key}")
    for file in IMAGES:
        if digest(ref / file) != item["referenceHashes"][file]:
            raise ValueError(f"Reference changed: {key} {file}")
    views = {}
    for camera in fixture["Views"]:
        view = camera["Name"]
        file = view + ".png"
        if digest(source / "0" / file) != digest(preview / file):
            raise ValueError(f"Different trial and preview images: {key} {file}")
        meta = report["surfaces"][view]
        rows, xy, _, projection = load_surface(source, view, meta, camera, item["size"])
        with Image.open(preview / (view + "-parts.png")) as image:
            parts = labels(np.array(image.convert("RGB")))

        def observe(*args):
            views[view] = attribute(meta, rows, xy, parts, *args)

        metrics, _, _ = maker["measure_view"](fixture, view, (ref, ""), (preview, ""), observer=observe)
        views[view].update({"projectionError": float(projection), "character": metrics["character"]})
    if set(views) != set(VIEWS):
        raise ValueError(f"Incomplete views for {key}")
    return {"hash": key, "views": views}


def summarize(records):
    groups = defaultdict(list)
    count = 0
    for card in records:
        for view, data in card["views"].items():
            count += 1
            for m in data["meshes"]:
                # Accessory slot numbers are user-selected and not comparable across cards.
                group = m["zone"] if m["role"] == "accessory" else m["slot"]
                groups[m["role"], group, m["part"]].append((card["hash"], view, m))
    output = []
    for (role, group, part), hits in groups.items():
        by_view = defaultdict(float)
        for key, view, mesh in hits:
            by_view[key, view] += mesh["estimatedLoss"]
        samples = sum(m["samples"] for _, _, m in hits)
        values = {name: sum(m[name] * m["samples"] for _, _, m in hits) / samples
                  for name in ("ssim", "mae", "missingCore", "extraCore", "sharedCore")}
        worst = sorted(by_view, key=lambda k: -by_view[k])[:8]
        output.append({"role": role, "group": group, "part": part, "samples": samples,
                       "cards": len({k for k, _ in by_view}), "views": len(by_view), **values,
                       "estimatedLoss": sum(by_view.values()) / count,
                       "worst": [{"hash": k, "view": v, "estimatedLoss": by_view[k, v]} for k, v in worst]})
    return sorted(output, key=lambda g: -g["estimatedLoss"])


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for arg in ("dataset", "trials", "renders", "output"):
        p.add_argument(arg, type=Path)
    p.add_argument("--jobs", type=int, default=2)
    args = p.parse_args()
    items = cases(args.dataset)
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        data = list(pool.map(lambda item: inspect(item, args.trials, args.renders), items))
    totals = summarize(data)
    write(args.output, {"method": "Projected independent grid, visible matching labels only. Transparent "
                          "layers are ambiguous. No assignment for gaps. Diagnostic estimates only.",
                        "cards": len(data), "ranking": totals, "records": data})
    for g in totals[:10]:
        print(g["role"], g["group"], g["part"], g["cards"], round(g["estimatedLoss"], 6))


if __name__ == "__main__":
    main()
