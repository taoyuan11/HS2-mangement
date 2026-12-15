"""Infer shared pose corrections from screen residuals and the independent renderer's own surface samples.

Optical flow is a diagnostic only. No images or displacements are warped for scoring or used by the viewer.
Requires OpenCV for the extract step. The fit step uses only NumPy and SciPy.
"""

import argparse
import math
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np
from PIL import Image
from scipy import sparse

from maker_dataset import VIEWS, cases, digest, read, write
from maker_diagnostics import PARTS
from maker_tune import fingerprint


def camera_projection(world, camera, size):
    """Return pixel centres and the Jacobian d(u,v)/d(x,y,z), including the depth derivative."""
    eye, target = (np.array([camera[key][a] for a in "xyz"], dtype=float) for key in ("Position", "Target"))
    width, height = size
    forward = target - eye
    forward /= np.linalg.norm(forward)
    right = np.cross([0, 1, 0], forward)
    right /= np.linalg.norm(right)
    focal = height * 0.5 / math.tan(math.radians(camera["Fov"]) * 0.5)
    axes = np.array([right, np.cross(right, forward)]) * focal
    ray = world - eye
    depth = ray @ forward
    if np.any(depth <= 0) or not np.isfinite(axes).all():
        raise ValueError("Invalid projection")
    xy = ray @ axes.T / depth[:, None]
    jacobian = (axes - xy[:, :, None] * forward) / depth[:, None, None]
    return xy + np.array([width, height]) * 0.5, jacobian


def correspondences(preview, ref, xy, close):
    """Filter ambiguous matches with forward-backward error and local normalized correlation."""
    import cv2

    def detail(image):
        gray = cv2.cvtColor(image, cv2.COLOR_RGB2GRAY)
        high = gray.astype("f") - cv2.GaussianBlur(gray, (0, 0), 2.5)
        return np.clip(0.67 * gray + 33 + high * 1.8, 0, 255).astype("u1")

    def flow(a, b):
        algorithm = cv2.DISOpticalFlow.create(cv2.DISOPTICAL_FLOW_PRESET_MEDIUM)
        algorithm.setFinestScale(2 if close else 1)
        algorithm.setPatchSize(8)
        algorithm.setPatchStride(3)
        return algorithm.calc(a, b, None)

    def mean(value):
        return cv2.boxFilter(value, -1, (19, 19))

    if not len(xy):
        return np.empty((0, 2), dtype="f"), np.empty(0, dtype="f")
    height, width = preview.shape[:2]
    left, top = np.maximum(0, xy.min(axis=0) - 96)
    right, bottom = np.minimum([width, height], xy.max(axis=0) + 97)
    rect = np.s_[top:bottom, left:right]
    a, b = detail(preview[rect]), detail(ref[rect])
    forward, backward = flow(a, b), flow(b, a)
    yy, xx = np.indices(a.shape, dtype="f")
    dst = np.stack([xx, yy], axis=-1) + forward
    x, y = (xy - [left, top]).T
    delta = forward[y, x]
    back = cv2.remap(backward, dst, None, cv2.INTER_LINEAR)[y, x]
    squared = ((delta + back) ** 2).sum(axis=1)
    a = a.astype("f")
    b = cv2.remap(b, dst, None, cv2.INTER_LINEAR).astype("f")
    ma, mb = mean(a), mean(b)
    va = np.maximum(mean(a * a) - ma**2, 0)
    vb = np.maximum(mean(b * b) - mb**2, 0)
    ncc = (mean(a * b) - ma * mb) / np.sqrt((va + 15) * (vb + 15))
    confidence = np.clip(ncc[y, x], 0, 1) ** 1.6 * np.exp(-squared / (44 if close else 18))
    confidence /= 1 + abs(a[y, x] - b[y, x]) * 0.021
    tx, ty = dst[y, x].T
    confidence[(tx < 0) | (ty < 0) | (tx >= a.shape[1] - 1) | (ty >= a.shape[0] - 1)] = 0
    return delta, confidence


def sample_plan(dataset, step):
    if not 2 <= step <= 32:
        raise ValueError("Choose a grid stride between 2 and 32")
    return {"cases": [{k: c[k] for k in ("hash", "card", "reference")} for c in dataset],
            "views": VIEWS, "variants": [{"save": True}], "sampleStep": step, "divide": 1}


def load_surface(directory, view, meta, camera, size):
    rows = np.fromfile(directory / (view + ".f32"), dtype="<f4").reshape(-1, 20)
    if len(rows) != meta["count"] or len(rows) > meta["visible"] or not np.isfinite(rows).all():
        raise ValueError("Invalid surface sample count or values")
    joints = meta["joints"]
    names = [j["name"] for j in joints]
    if names != sorted(set(names)) or [j["index"] for j in joints] != list(range(len(names))):
        raise ValueError("Invalid surface joint order")
    indices = rows[:, 16:20]
    weights = rows[:, 12:16]
    if (np.any(indices < 0) or np.any(indices >= len(names)) or np.any(indices != np.trunc(indices)) or
            np.any(weights < 0) or not np.allclose(weights.sum(axis=1), 1, atol=1e-4)):
        raise ValueError("Invalid skinning weights")
    xy = rows[:, :2].astype(np.int32)
    if (np.any(xy != rows[:, :2]) or np.any(xy < 0) or np.any(xy >= size) or
            np.any(rows[:, 2] < 1) or np.any(rows[:, 2] > 7) or
            np.any(rows[:, 3] < 0) or np.any(rows[:, 3] >= len(meta["meshes"]))):
        raise ValueError("Invalid surface labels or locations")
    projected, jacobian = camera_projection(rows[:, 4:7], camera, size)
    error = np.linalg.norm(projected - xy - 0.5, axis=1).max(initial=0)
    if not np.isfinite(error) or error > 0.05:
        raise ValueError(f"Independent pose does not project to the requested pixels ({error:.4f}px)")
    return rows, xy, jacobian, error


def extract_card(item, trials, dest):
    key = item["hash"]
    reference = Path(item["reference"])
    source = trials / key
    report = read(trials / (key + ".json"))
    fixture = read(reference / "fixture.json")
    if (report["hash"] != key or report["divide"] != 1 or set(report["surfaces"]) != set(VIEWS)
            or [fixture["Width"], fixture["Height"]] != item["size"]):
        raise ValueError("Only full-resolution, matching four-view baselines may be used")
    result = {}
    for camera in fixture["Views"]:
        view = camera["Name"]
        meta = report["surfaces"][view]
        rows, xy, jacobian, error = load_surface(source, view, meta, camera, item["size"])
        file = view + ".png"
        if digest(reference / file) != item["referenceHashes"][file]:
            raise ValueError(f"Reference changed: {key} {view}")
        images = []
        for path in (source / "0" / file, reference / file):
            with Image.open(path) as image:
                if list(image.size) != item["size"]:
                    raise ValueError(f"Incorrect dimensions: {path}")
                images.append(np.array(image.convert("RGB")))
        delta, confidence = correspondences(*images, xy, item["portrait"] or view == "face")
        good = (confidence > 0.05) & np.isfinite(delta).all(axis=1)
        joints, meshes = meta["joints"], meta["meshes"]
        folder = dest / key
        folder.mkdir(exist_ok=True)
        np.savez(folder / (view + ".npz"), rows=rows[good], jacobian=jacobian[good].astype("f"),
                 delta=delta[good], confidence=confidence[good], names=[j["name"] for j in joints],
                 centers=np.array([j["position"] for j in joints], dtype="f"),
                 slots=[m["slot"] for m in meshes], roles=[m["role"] for m in meshes])
        result[view] = {"visible": meta["visible"], "samples": len(rows), "reliable": int(good.sum()),
                        "projectionError": float(error)}
    return key, result


def extract(dataset, trials, dest, jobs):
    import cv2

    cv2.setNumThreads(1)
    dest.mkdir(parents=True)
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        report = {}
        for key, stats in pool.map(lambda item: extract_card(item, trials, dest), dataset):
            report[key] = stats
            print(f"{len(report)}/{len(dataset)} {key}", flush=True)
    write(dest / "summary.json", report)


def gather(dataset, directory, limit=900, confidence=0.22, seed=6147):
    """Balance independent cameras and cap memory. Joint indices are local to each card."""
    rng = np.random.default_rng(seed)
    fields = ("card", "view", "part", "point", "weights", "joints", "jacobian", "delta", "confidence", "count")
    values = {k: [] for k in fields}
    index, centers = {}, []
    for cid, item in enumerate(dataset):
        folder = directory / item["hash"]
        origins = {}
        for vid, view in enumerate(VIEWS):
            with np.load(folder / (view + ".npz"), allow_pickle=False) as data:
                remap = []
                for joint, pos in zip(data["names"].tolist(), data["centers"], strict=True):
                    joint_id = index.setdefault(joint, len(index))
                    if not np.allclose(origins.setdefault(joint_id, pos), pos, atol=1e-5):
                        raise ValueError("Varying poses across cameras")
                    remap.append(joint_id)
                valid = np.flatnonzero(data["confidence"] >= confidence)
                if len(valid) > limit:
                    valid = rng.choice(valid, limit, replace=False)
                if not len(valid):
                    continue
                rows = data["rows"][valid]
                values["card"].append(np.full(len(valid), cid, dtype="i"))
                values["view"].append(np.full(len(valid), vid, dtype="i"))
                values["part"].append(rows[:, 2].astype("i"))
                values["point"].append(rows[:, 4:7])
                values["weights"].append(rows[:, 12:16])
                values["joints"].append(np.asarray(remap, dtype="i")[rows[:, 16:20].astype("i")])
                values["count"].append(np.full(len(valid), len(valid), dtype="i"))
                for field in ("jacobian", "delta", "confidence"):
                    values[field].append(data[field][valid])
        centers.append(origins)
    if not values["card"]:
        raise ValueError("No reliable samples")
    data = {k: np.concatenate(v) for k, v in values.items()}
    positions = np.zeros((len(dataset), len(index), 3), dtype="f")
    for i, mapping in enumerate(centers):
        for joint, origin in mapping.items():
            positions[i, joint] = origin
    return data, list(index), positions


def design(data, centers):
    # Linearize around the current pose. A point with offset p rotates by omega cross p.
    # J dot (omega cross p) equals (p cross J) dot omega. Rotations here are radians.
    row, entry = np.nonzero(data["weights"] > 0.01)
    joint = data["joints"][row, entry]
    relative = data["point"][row] - centers[data["card"][row], joint]
    jac = data["jacobian"][row]
    blocks = np.concatenate((jac, jac * relative[:, None], np.cross(relative[:, None], jac)), axis=2)
    blocks *= data["weights"][row, entry, None, None]
    rows = np.broadcast_to(row[:, None, None] * 2 + np.arange(2)[None, :, None], blocks.shape)
    cols = np.broadcast_to(joint[:, None, None] * 9 + np.arange(9)[None, None, :], blocks.shape)
    return sparse.coo_matrix((blocks.astype(float).ravel(), (rows.ravel(), cols.ravel())),
                             shape=(len(data["point"]) * 2, centers.shape[1] * 9)).tocsr()


def solve(data, matrix, training, strength, steps=6):
    """Cauchy iteratively reweighted least squares with a prior towards the current geometry."""
    if not np.any(training) or strength <= 0:
        raise ValueError("Require training observations and positive regularization")
    prior = np.tile([0.08, 0.08, 0.08, 0.025, 0.02, 0.035, 0.023, 0.023, 0.023], matrix.shape[1] // 9)
    y = data["delta"].astype(float)
    error = y
    magnification = np.sqrt((data["jacobian"] ** 2).sum(axis=2).mean(axis=1))
    weights = training * data["confidence"] ** 1.4 / (data["count"] ** 0.25 * magnification ** 0.76)
    penalty = (strength * 0.044 / prior) ** 2
    for step in range(steps):
        radius = (1 if step else 2) * (1.1 + 0.031 * magnification)
        w = np.repeat(weights / np.sqrt(1 + np.sum(error**2, axis=1) / radius**2), 2)
        a = matrix.multiply(w[:, None]).tocsr()
        c = np.linalg.solve((a.T @ a).toarray() + np.diag(penalty), a.T @ (w * y.ravel()))
        error = y - (matrix @ c).reshape(-1, 2)
    return c.reshape(-1, 9), error


def motion_report(data, error, select):
    before, after = (np.linalg.norm(a, axis=1) for a in (data["delta"], error))

    def stats(mask):
        return {"matches": int(mask.sum()), "cards": len(np.unique(data["card"][mask])),
                "medianBeforePx": float(np.median(before[mask])), "medianAfterPx": float(np.median(after[mask])),
                "p90BeforePx": float(np.percentile(before[mask], 90)), "p90AfterPx": float(np.percentile(after[mask], 90))}

    if not np.any(select):
        raise ValueError("No reliable observations for a required split")
    return {"all": stats(select),
            "views": {VIEWS[i]: stats(select & (data["view"] == i)) for i in np.unique(data["view"][select])},
            "parts": {PARTS[i]: stats(select & (data["part"] == i)) for i in np.unique(data["part"][select])}}


def fit(dataset, directory, limit=900, strength=0.44, seed=6147):
    summary = read(directory / "summary.json")
    if set(summary) != {i["hash"] for i in dataset} or any(set(rec) != set(VIEWS) for rec in summary.values()):
        raise ValueError("Incomplete motion samples")
    families = [fingerprint(item) for item in dataset]
    groups = sorted(set(families))
    if len(groups) < 2:
        raise ValueError("Fit requires at least two distinct companion packages")
    np.random.default_rng(seed).shuffle(groups)
    test = set(groups[:max(1, len(groups) // 4)])
    training = np.array([f not in test for f in families])
    data, names, centers = gather(dataset, directory, limit, seed=seed)
    selected = training[data["card"]]
    matrix = design(data, centers)
    transforms, residual = solve(data, matrix, selected, strength)
    suggestions = {}
    for i, (name, transform) in enumerate(zip(names, transforms, strict=True)):
        influenced = selected & np.any((data["joints"] == i) & (data["weights"] > 0.1), axis=1)
        support = len({families[c] for c in np.unique(data["card"][influenced])})
        if support < 3:
            continue
        suggestions[name] = {
            "families": support, "matches": int(influenced.sum()), "translation": transform[:3].tolist(),
            "scaleDelta": transform[3:6].tolist(), "degrees": np.degrees(transform[6:]).tolist(),
            "pivot": "current world joint", "axes": "world",
        }
    return {"method": "linearized residuals only, verify every candidate by rendering",
            "seed": seed, "strength": strength, "trainingFamilies": len(groups) - len(test), "testFamilies": len(test),
            "training": motion_report(data, residual, selected), "holdout": motion_report(data, residual, ~selected),
            "suggestions": suggestions}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    stages = parser.add_subparsers(dest="stage", required=True)
    plan = stages.add_parser("plan")
    plan.add_argument("dataset", type=Path)
    plan.add_argument("output", type=Path)
    plan.add_argument("--step", type=int, default=4)
    plan.add_argument("--cache", type=Path)
    extract_parser = stages.add_parser("extract")
    extract_parser.add_argument("dataset", type=Path)
    extract_parser.add_argument("trials", type=Path)
    extract_parser.add_argument("folder", type=Path)
    extract_parser.add_argument("--jobs", type=int, default=2)
    fit_parser = stages.add_parser("fit")
    fit_parser.add_argument("dataset", type=Path)
    fit_parser.add_argument("folder", type=Path)
    fit_parser.add_argument("output", type=Path)
    fit_parser.add_argument("--strength", type=float, default=0.44)
    fit_parser.add_argument("--limit", type=int, default=900)
    args = parser.parse_args()
    dataset = cases(args.dataset)
    if args.stage == "plan":
        config = sample_plan(dataset, args.step)
        if args.cache:
            config["cache"] = str(args.cache.resolve())
        write(args.output, config)
    elif args.stage == "extract":
        extract(dataset, args.trials, args.folder, args.jobs)
    else:
        result = fit(dataset, args.folder, args.limit, args.strength)
        write(args.output, result)
        print(result["holdout"]["all"])


if __name__ == "__main__":
    main()
