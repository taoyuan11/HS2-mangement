"""Measure local outline differences and fit common bind-space shape corrections.

Only the independent mesh has part labels. Match its edges to both RGB images at several
contrast thresholds. A missing match contributes no fitting constraint. This proposal stage
does not change the foreground masks or scoring used for the final comparison.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import cv2
import numpy as np
from PIL import Image
from scipy import sparse
from scipy.spatial import cKDTree

import maker_surface as surface
import maker_contours as contours
from maker_dataset import VIEWS, cases, digest, read, write
from maker_diagnostics import PARTS, labels
from maker_motion import load_surface
from maker_surface import palette_inputs
from maker_tune import fingerprint, reserved_families


def outline(distances, threshold):
    """Boundary pixel positions and outward normals, including large interior holes."""
    mask = cv2.morphologyEx((distances > threshold).astype("u1"), cv2.MORPH_CLOSE, np.ones((5, 5), "u1"))
    paths, _ = cv2.findContours(mask, cv2.RETR_LIST, cv2.CHAIN_APPROX_NONE)
    lines = [c[:, 0] for c in paths if len(c) > 24]
    if not lines:
        return np.empty((0, 2), "f"), np.empty((0, 2), "f")
    xy = np.concatenate(lines, axis=0)[::2]
    x, y = xy.T
    # A line at the edge of a cropped portrait need not be part of the silhouette.
    xy = xy[(x > 5) & (y > 5) & (x < mask.shape[1] - 5) & (y < mask.shape[0] - 5)]
    x, y = xy.T
    smooth = cv2.GaussianBlur(mask.astype("f"), (17, 17), 3.27)
    normal = np.column_stack([smooth[y, x - 1] - smooth[y, x + 1], smooth[y - 1, x] - smooth[y + 1, x]])
    magnitude = np.linalg.norm(normal, axis=1)
    keep = magnitude > .096
    return xy[keep].astype("f"), normal[keep] / magnitude[keep, None]


def match(xy, normals, target, directions, penalty):
    """Match oriented edges. Positive distance means the target extends farther out."""
    if not len(target) or not len(xy):
        return np.zeros(len(xy)), np.zeros(len(xy))
    tree = cKDTree(np.column_stack([target, directions * penalty]))
    _, indices = tree.query(np.column_stack([xy, normals * penalty]))
    delta = target[indices] - xy
    agreement = (directions[indices] * normals).sum(1)
    along = (delta * normals).sum(1)
    across = delta[:, 0] * normals[:, 1] - delta[:, 1] * normals[:, 0]
    evidence = np.exp(-.5 * (across / (3. + .39 * abs(along))) ** 2)
    evidence *= np.maximum(0, agreement) ** 4 / (1 + (along / 39) ** 2)
    return along, evidence


def measure(reference, preview, part, rows, close, spacing):
    xy, normals = outline(part, 0)
    if not len(rows):
        raise ValueError("No projected mesh positions")
    distance, indices = cKDTree(rows[:, :2]).query(xy)
    keep = distance <= min(9, spacing * 1.5)
    xy, normals, indices = xy[keep], normals[keep], indices[keep]
    shifts, weights = [], []
    for threshold in (11, 22, 38, 59):
        a, wa = match(xy, normals, *outline(reference, threshold), 27 if close else 15)
        b, wb = match(xy, normals, *outline(preview, threshold), 22 if close else 13)
        shifts.append(a - b)
        weights.append(wa * wb / (1 + (b / (9.3 if close else 5.8)) ** 2))
    delta, weight = np.stack(shifts), np.stack(weights)
    total = np.maximum(1e-8, weight.sum(axis=0))
    mean = np.sum(weight * delta, axis=0) / total
    scatter = np.sqrt(np.sum(weight * (delta - mean) ** 2, axis=0) / total)
    confidence = weight.mean(axis=0) / (1 + (scatter / (2.75 + .18 * abs(mean))) ** 2)
    return indices, xy, normals, mean.astype("f"), confidence.astype("f")


def summarize(delta, confidence):
    if not len(delta):
        return {"points": 0}
    return {"points": len(delta), "meanAbsolutePixels": float(np.average(abs(delta), weights=confidence)),
            "signedPixels": float(np.average(delta, weights=confidence)),
            "p90AbsolutePixels": float(np.percentile(abs(delta), 90))}


def prepare_one(item, rendered, diagnostics, trials, output):
    key = item["hash"]
    preview, reference, trial = rendered / key, Path(item["reference"]), trials / key
    report, evaluated = read(trials / (key + ".json")), read(diagnostics / (key + ".json"))
    if (report["hash"] != key or report["divide"] != 1 or evaluated["hash"] != key or
            evaluated["referenceHashes"] != item["referenceHashes"] or evaluated["cameraError"] > .0001):
        raise ValueError("Outline fitting needs matching verified full-resolution trials and renders")

    def verified(path, expected):
        if digest(path) != expected[path.name]:
            raise ValueError(f"Changed input: {path}")
        with Image.open(path) as image:
            if list(image.size) != item["size"]:
                raise ValueError("Wrong input image dimensions")
            return np.asarray(image.convert("RGB"))

    def distance(folder, checksums, view):
        images = [verified(folder / f"{view}{suffix}.png", checksums) for suffix in ("", "-background")]
        return cv2.GaussianBlur(np.max(cv2.absdiff(*images), axis=2), (5, 5), .89)

    destination = output / key
    destination.mkdir()
    if digest(reference / "fixture.json") != item["referenceHashes"]["fixture.json"]:
        raise ValueError("Camera fixture changed")
    summary = {}
    for camera in read(reference / "fixture.json")["Views"]:
        view = camera["Name"]
        if view not in VIEWS or digest(trial / "0" / (view + ".png")) != evaluated["previewHashes"][view + ".png"]:
            raise ValueError(f"Independent sample render and preview differ for {key} {view}")
        meta = report["surfaces"][view]
        rows, _, jac, _ = load_surface(trial, view, meta, camera, item["size"])
        names = [joint["name"] for joint in meta["joints"]]
        rest, linear, body = palette_inputs(report["rig"], names)
        a = distance(reference, item["referenceHashes"], view)
        b = distance(preview, evaluated["previewHashes"], view)
        part = labels(verified(preview / (view + "-parts.png"), evaluated["previewHashes"]))
        indices, xy, n, delta, confidence = measure(a, b, part, rows, view == "face" or item["portrait"], meta["step"])
        keep = confidence > .11
        indices, xy, n = indices[keep], xy[keep], n[keep]
        delta, confidence = delta[keep], confidence[keep]
        values = {}
        for code in np.unique(rows[indices, 2]):
            valid = rows[indices, 2] == code
            values[PARTS[int(code)]] = summarize(delta[valid], confidence[valid])
        summary[view] = {**summarize(delta, confidence), "parts": values}
        np.savez(destination / (view + ".npz"), rows=rows[indices], xy=xy, normals=n, delta=delta, confidence=confidence,
                 jac=jac[indices].astype("f"), names=names, rest=rest, linear=linear, body=body)
    if set(summary) != set(VIEWS):
        raise ValueError("Missing outline views")
    return key, summary, {j["name"]: i for i, j in enumerate(report["rig"]["palette"])}


def prepare(items, rendered, diagnostics, trials, output, jobs):
    if not 1 <= jobs <= 12:
        raise ValueError("Use between 1 and 12 workers")
    cv2.setNumThreads(1)
    output.mkdir(parents=True, exist_ok=False)
    results, palette = {}, {}
    with ThreadPoolExecutor(jobs) as pool:
        def worker(item):
            return prepare_one(item, rendered, diagnostics, trials, output)
        for key, summary, bindings in pool.map(worker, items):
            results[key] = summary
            for name, index in bindings.items():
                if palette.setdefault(name, index) != index:
                    raise ValueError("Inconsistent palette")
            print(f"{len(results)}/{len(items)}  {key}", flush=True)
    totals = {}
    for view in VIEWS:
        values = [row[view] for row in results.values() if row[view]["points"]]
        if values:
            weights = [record["points"] for record in values]
            totals[view] = {"points": sum(weights), "meanAbsolutePixels": float(np.average(
                [record["meanAbsolutePixels"] for record in values], weights=weights))}
    write(output / "summary.json", {"cards": results, "palette": palette, "views": totals})


def sample_view(data, region, rng, limit):
    rows = data["rows"]
    rest = data["rest"]
    linear = data["linear"]
    names = data["names"].tolist()
    if region in contours.ROLES:
        coords = contours.section(region, rows[:, 7:10], dict(zip(names, rest, strict=True)))
        keep = np.isin(rows[:, 2], contours.ROLES[region]) & (coords[3] > .04)
    else:
        keys, terms = surface.GROUPS[region]
        remap = np.array([keys.index(k) if k in keys else -1 for k in names], dtype="i")
        keep = remap[rows[:, 16].astype("i")] >= 0
    indices = np.flatnonzero(keep)
    if len(indices) < 4:
        return None
    if len(indices) > limit:
        indices = np.sort(rng.choice(indices, limit, replace=False))

    selected = rows[indices]
    projection = np.einsum("na,nab->nb", data["normals"][indices], data["jac"][indices])
    scale = np.linalg.norm(projection, axis=1)
    if not np.isfinite(scale).all() or (scale <= 0).any():
        raise ValueError("Invalid projection of surface normal")
    projection = (projection / scale[:, None])[:, None]
    if region in contours.ROLES:
        joints = selected[:, 16:20].astype("i")
        if np.any(joints < 0) or np.any(joints >= len(linear)):
            raise ValueError("Out-of-range joint")
        skin = (linear[joints] * selected[:, 12:16, None, None]).sum(axis=1)
        basis = contours.design(region, tuple(c[indices] for c in coords), projection @ skin, data["body"])
    else:
        factors = surface.factors(data["body"], terms)
        basis = surface.bind_design(selected, projection, remap, rest, linear, factors, len(keys))

    confidence = data["confidence"][indices]
    weights = confidence ** 1.2 * np.sqrt(scale / 75.) / max(10, len(indices)) ** .47
    return basis, data["delta"][indices] / scale, scale, weights


def observations(items, folder, region, limit, seed):
    if not 8 <= limit <= 2000:
        raise ValueError("Use 8 to 2000 observations per view")
    matrices, shifts, scales, weights, families = [], [], [], [], []
    for item in items:
        rng = np.random.default_rng(seed ^ int(item["hash"][:8], 16))
        for view in VIEWS:
            with np.load(folder / item["hash"] / (view + ".npz"), allow_pickle=False) as data:
                sample = sample_view(data, region, rng, limit)
            if sample is not None:
                basis, delta, scale, weight = sample
                matrices.append(basis)
                shifts.append(delta)
                scales.append(scale)
                weights.append(weight)
                families.extend([fingerprint(item)] * len(weight))
    if not matrices:
        raise ValueError("No usable outline observations")
    return (sparse.vstack(matrices, format="csr"), np.concatenate(shifts).astype(float),
            np.concatenate(scales).astype(float), np.concatenate(weights).astype(float), families)


def solve(system, held, strength, iterations):
    """Fit signed distances on training families, downweighting occlusions and false matches."""
    if not (0 < strength < 1 and 1 <= iterations <= 100):
        raise ValueError("Invalid fit controls")
    matrix, y, scale, weights, families = system
    train = np.array([key not in held for key in families])
    if not train.any() or train.all():
        raise ValueError("Need enough outline samples for both training and holdout")
    base = weights * train
    base /= base.sum()
    matrix = matrix.astype(float)
    penalty = strength * np.eye(matrix.shape[1])
    residual = y
    for j in range(iterations):
        radius = (.064 + 1.32 / scale) * (1.67 if j < 2 else 1.)
        w = base / np.sqrt(1 + (residual / radius) ** 2)
        normal = (matrix.T @ matrix.multiply(w[:, None])).toarray()
        values = np.linalg.solve(normal + penalty, matrix.T @ (w * y))
        residual = y - matrix @ values
    gain = np.abs(y) - np.abs(residual)

    def report(mask):
        def mean(v):
            return float(np.average(v[mask], weights=weights[mask]))
        return {"families": len({f for i, f in enumerate(families) if mask[i]}), "samples": int(mask.sum()),
                "baselinePixels": mean(np.abs(y * scale)), "predictedPixels": mean(np.abs(residual * scale)),
                "gain": mean(gain), "gainPixels": mean(gain * scale)}

    training, test = report(train), report(~train)
    return values, {"training": training, "holdout": test,
                    "proposeForRendering": all(r["gain"] > 0 and r["gainPixels"] > 0 for r in (training, test))}


def fit(items, args):
    meta = read(args.folder / "summary.json")
    if set(meta["cards"]) != {item["hash"] for item in items}:
        raise ValueError("Measurements do not correspond to this card selection")
    region, seed = args.region, args.seed
    held = reserved_families([fingerprint(item) for item in items], seed)
    data = observations(items, args.folder, region, args.limit, seed)
    values, report = solve(data, held, args.strength, args.iterations)
    args.output.mkdir(parents=True, exist_ok=False)
    if region in contours.PROFILES:
        result = contours.profile_result(items, meta["palette"], values, report, region, seed,
                                         args.limit, args.strength, args.iterations)
        contours.write_probe(args, result)
    else:
        keys, terms = surface.GROUPS[region]
        coefficients = values.reshape(len(terms), len(keys), 9) * surface.SCALES
        parameters = {key: dict(zip(keys, row.tolist(), strict=True))
                      for key, row in zip(terms, coefficients, strict=True)}
        result = {"seed": seed, "palette": meta["palette"], "limit": args.limit,
                  "strength": args.strength, "iterations": args.iterations,
                  "holdout": sorted(i["hash"] for i in items if fingerprint(i) in held),
                  "groups": {region: {**report, "parameters": parameters}}}
        write(args.output / "fit.json", result)
        print(region, report, flush=True)
        if report["proposeForRendering"]:
            surface.probe_spec(args.output / "probe.json", args.source, result)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dataset", type=Path)
    parser.add_argument("folder", type=Path, help="directory for the measured outline constraints")
    actions = parser.add_subparsers(dest="action", required=True)
    scan = actions.add_parser("prepare")
    scan.add_argument("rendered", type=Path)
    scan.add_argument("diagnostics", type=Path)
    scan.add_argument("trials", type=Path)
    scan.add_argument("--jobs", type=int, default=2)
    fitting = actions.add_parser("fit")
    fitting.add_argument("region", choices=tuple(contours.PROFILES) + ("arms",))
    fitting.add_argument("output", type=Path)
    fitting.add_argument("--seed", type=int, default=441)
    fitting.add_argument("--limit", type=int, default=430)
    fitting.add_argument("--strength", type=float, default=.000002)
    fitting.add_argument("--iterations", type=int, default=7)
    fitting.add_argument("--source", type=Path, default=Path(__file__).resolve().parents[2] /
                         "src/HS2Manager.NativeRendering/Shaders/Independent.hlsl")
    args = parser.parse_args()
    items = cases(args.dataset)
    if args.action == "prepare":
        prepare(items, args.rendered, args.diagnostics, args.trials, args.folder, args.jobs)
    else:
        fit(items, args)


if __name__ == "__main__":
    main()
