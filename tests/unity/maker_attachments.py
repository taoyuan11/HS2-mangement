"""Fit smooth, shared accessory corrections to multiscale patches and signed outlines.

Inputs are measurements from the independent preview and authenticated reference
images. Only a proposal in independent bind space is emitted. Test it with a
fresh render before changing the runtime.
"""

import argparse
from pathlib import Path

import numpy as np
from scipy import sparse

from maker_dataset import VIEWS, cases, read, write
from maker_joint_fit import LEVELS, projection, slider_matrix, sparsity
from maker_surface import Kernels, fit_design, palette_inputs
from maker_tune import fingerprint, reserved_families


GROUPS = {
    "fringe": (4, ("N_Head",), (.027, .065, .046), (0, 9, 10, 11, 18)),
    "pins": (6, ("N_Head",), (.029, .047, .049), (0, 9)),
    "crown": (6, ("cf_J_Head",), (.037, .063, .063), (0, 9, 10, 11, 18)),
    "back": (6, ("N_Back",), (.08, .13, .13), (0, 9)),
    "ribbons": (6, ("cf_J_ArmUp00_L", "cf_J_ArmUp00_R"), (.15, .17, .19), ()),
}
SLIDER_GAIN = .66


def features(points, cubic):
    """Return the centered positional basis, bounded even at the ends of long drapes."""
    x, y, z = (points / np.sqrt(1 + .39 * points ** 2)).T
    xx, yy, zz = x * x - .34, y * y - .34, z * z - .34
    terms = [np.ones_like(x), x, y, z, .67*x*y, .67*x*z, .67*y*z, .58*xx, .58*yy, .58*zz]
    if cubic:
        terms.extend([.42*x*y*z, .42*x*yy, .42*x*zz, .42*y*xx, .42*y*zz, .42*z*xx, .42*z*yy])
    return np.stack(terms, axis=1)


def ramp(values, a, b):
    t = np.clip((values - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def anchors(data, group, rig):
    tag, bindings, _, _ = GROUPS[group]
    rows, names = data["rows"], data["names"]
    rest, linear, body = palette_inputs(rig, names)
    if (not np.array_equal(data["body"], body) or not np.array_equal(data["linear"], linear)
            or not np.array_equal(data["rest"], rest)):
        raise ValueError("Mismatched pose, bind points or slider values")
    joints = rows[:, 16:20]
    weights = rows[:, 12:16]
    if (joints.shape[1] != 4 or not np.isfinite(rows).all() or np.any((joints < 0) | (joints >= len(names)))
            or not np.array_equal(joints, joints.astype("i")) or np.any((weights < 0) | (weights > 1.0001))):
        raise ValueError("Invalid skinning sample")
    bones = names[joints.astype("i")]
    origins = {j["name"]: np.asarray(j["rest"], dtype="f") for j in rig["palette"]}
    for side, name in enumerate(bindings):
        weight = ((bones == name) * weights).sum(1)
        selected = (weight > .065) & (rows[:, 2] == tag)
        if not selected.any():
            continue
        head = group in ("fringe", "pins", "crown")
        point = rows[:, 7:10] - origins["cf_J_Head" if head else name]
        if side:
            point[:, 0] *= -1
        if head:
            point[:, 1] -= .49
            weight *= 1 - ramp(np.linalg.norm(point * [1, .68, 1], axis=1), 2.4, 5.)
        else:
            point /= [3., 6., 4.]
            if group == "ribbons":
                weight *= ramp(np.linalg.norm(point, axis=1), .18, 1)
        weight[~selected] = 0
        yield point, weight, -1 if side else 1


def sample(data, rig, group, limit, rng, outline=False):
    panels = list(anchors(data, group, rig))
    if not panels:
        return None
    eligible = np.flatnonzero(sum(w for _, w, _ in panels) > .03)
    count = len(eligible)
    if count < 4:
        return None
    if count > limit:
        eligible = np.sort(rng.choice(eligible, limit, replace=False))
    rows = data["rows"][eligible]
    linear = data["linear"][rows[:, 16:20].astype("i")]
    skin = (linear * rows[:, 12:16, None, None]).sum(1)
    slope = (data["jac"][eligible] @ skin) * np.array(GROUPS[group][2], dtype="f")
    if outline:
        slope = (slope * data["normals"][eligible, :, None]).sum(1, keepdims=True)
    # When two anchors affect the same vertex, project each local frame and
    # add the weighted displacements before comparing the result to the target.
    matrix = 0
    for points, weight, sign in panels:
        basis = features(points[eligible], group == "back")
        projected = slope * weight[eligible, None, None]
        projected[:, :, 0] *= sign
        matrix += (projected[:, :, None, :] * basis[:, None, :, None]).reshape(-1, 3 * basis.shape[1])
    matrix[np.abs(matrix) < .0032] = 0
    if outline:
        weight = data["confidence"][eligible] ** 1.3 * min(1, count/320) ** .56
        target = data["delta"][eligible]
    else:
        weight = data["weight"][eligible] * min(1, count/1600) ** .78
        target = eligible
    if (not np.isfinite(matrix).all() or not np.isfinite(weight).all() or np.any(weight <= 0)
            or not np.isfinite(target).all()):
        raise ValueError("Invalid attachment observations")
    return sparse.csr_matrix(matrix), weight / len(eligible), target


def design(items, fields, outlines, trials, group, limit, seed):
    patches, edges, bodies, records = [], [], [], []
    weights, confidence, distances, families, edge_families = [], [], [], [], []
    for item in items:
        key = item["hash"]
        folder = fields / key
        report = read(trials / (key + ".json"))
        if report["hash"] != key or report["divide"] != 1:
            raise ValueError(f"Unexpected independent render for {key}")
        rig, family = report["rig"], fingerprint(item)
        rng = np.random.default_rng(int(key[:8], 16) ^ seed)
        local, outline = [], []
        for view in VIEWS:
            with np.load(folder / (view + ".npz"), allow_pickle=False) as data:
                row = sample(data, rig, group, limit, rng)
            if row is None:
                continue
            matrix, weight, indices = row
            local.append(matrix)
            weights.append(weight)
            families.extend([family] * len(weight))
            records.append((folder, view, indices))
            with np.load(outlines / key / (view + ".npz"), allow_pickle=False) as data:
                edge = sample(data, rig, group, limit // 2, rng, outline=True)
            if edge is not None:
                matrix, weight, target = edge
                outline.append(matrix)
                confidence.append(weight)
                distances.append(target)
                edge_families.extend([family] * len(target))
        if local:
            patches.append(sparse.vstack(local))
            width = local[0].shape[1]
            edges.append(sparse.vstack(outline) if outline else sparse.csr_matrix((0, width), dtype="f"))
            bodies.append(rig["body"])
    if not distances or len(set(families)) < 4 or len(families) > 1000000:
        raise ValueError("Require signed outlines, 4+ visible families and at most one million samples")
    sliders = slider_matrix(bodies, GROUPS[group][3])
    sliders[:, 1:] *= SLIDER_GAIN
    identity = np.eye(width, dtype="f")
    patches = projection(sparse.block_diag(patches, format="csr"), sliders, identity)
    edges = projection(sparse.block_diag(edges, format="csr"), sliders, identity)
    return ((patches, np.concatenate(weights), families, records),
            (edges, np.concatenate(confidence), edge_families, np.concatenate(distances)), width)


def outline_loss(parameters, matrix, target, weights, strength):
    """Robust signed distance penalty. A zero weight completely excludes a held-out row."""
    error = ((matrix @ parameters) - target) / 6.5
    scale = np.hypot(1., error)
    cost = strength * (weights @ (scale - 1))
    return cost, matrix.T @ (weights * error * (strength / 6.5) / scale)


def fit(items, fields, outlines, trials, group, kernels, limit, seed, iterations):
    samples, (edges, confidence, families, target), width = design(items, fields, outlines, trials, group, limit, seed)
    held = reserved_families([fingerprint(item) for item in items], seed)
    training = np.array([family not in held for family in families])
    if not training.any():
        raise ValueError("No training outlines")
    weights = training * confidence
    weights /= weights.sum()
    terms = GROUPS[group][3]
    strength = .004 if group == "back" else .023

    def regularize(x):
        loss, gradient = outline_loss(x, edges, target, weights, strength)
        if terms:
            penalty, slope = sparsity(x, width, .00017)
            loss += penalty
            gradient += slope
        return loss, gradient

    regularization = .00022 if group == "back" else .00031
    x, record = fit_design(items, group, kernels, samples, seed, regularization, iterations,
                           bound=1.65, stages=LEVELS, penalty=regularize)
    coefficients = x.reshape(-1, width // 3, 3) * GROUPS[group][2]
    coefficients[1:] *= SLIDER_GAIN
    gains = np.abs(target) - np.abs(edges @ x - target)
    for key, mask in [("training", training), ("holdout", ~training)]:
        record[key]["outlineCount"] = int(mask.sum())
        record[key]["outlineGainPx"] = float(gains[mask].mean()) if mask.any() else None
    record["terms"] = list(terms)
    record["coeff"] = coefficients.round(6).tolist()
    return record


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ["dataset", "fields", "outlines", "trials", "output"]:
        parser.add_argument(key, type=Path)
    parser.add_argument("--library", type=Path, required=True, help="built hs2_maker_surface.dll")
    parser.add_argument("--groups", nargs="+", choices=tuple(GROUPS), default=list(GROUPS))
    parser.add_argument("--seed", type=int, default=441)
    parser.add_argument("--limit", type=int, default=810)
    parser.add_argument("--iterations", type=int, default=23)
    args = parser.parse_args()
    if not (8 <= args.limit <= 3000 and 1 <= args.iterations <= 150 and args.seed >= 0):
        parser.error("Invalid sample limit, iteration count or seed")
    if args.output.exists():
        parser.error("Choose a new output file")
    items = cases(args.dataset)
    summaries = [read(folder / "summary.json") for folder in (args.fields, args.outlines)]
    for meta in summaries:
        if set(meta["cards"]) != {i["hash"] for i in items} or any(
                set(row) != set(VIEWS) for row in meta["cards"].values()):
            raise ValueError("Incomplete or mismatched fields")
    if summaries[0]["palette"] != summaries[1]["palette"]:
        raise ValueError("Outline and patch palette disagree")
    kernels = Kernels(args.library)
    held = reserved_families([fingerprint(item) for item in items], args.seed)
    result = {"space": "independent bind pose", "seed": args.seed, "limit": args.limit,
              "iterations": args.iterations, "holdout": sorted(i["hash"] for i in items if fingerprint(i) in held),
              "groups": {}}
    for group in dict.fromkeys(args.groups):
        row = fit(items, args.fields, args.outlines, args.trials, group, kernels, args.limit, args.seed, args.iterations)
        result["groups"][group] = row
        print(group, row["training"], row["holdout"], flush=True)
    write(args.output, result)


if __name__ == "__main__":
    main()
