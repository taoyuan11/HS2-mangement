"""Fit joint corrections with bounded body sliders and bilateral symmetry.

Each visibility sample is stored once. The much smaller slider and symmetry
matrices are applied per character in both the forward and adjoint passes.
Write only a shared proposal and an optional shader for independent rerendering.
"""

import argparse
from pathlib import Path

import numpy as np
from scipy import sparse
from scipy.sparse.linalg import LinearOperator

from maker_dataset import VIEWS, cases, read, write
from maker_surface import Kernels, bind_design, fit_design, probe_spec
from maker_tune import fingerprint, reserved_families

GROUPS = {
    "spine": ("cf_J_Hips", "cf_J_Spine01", "cf_J_Spine02", "cf_J_Neck"),
    "upper": tuple(f"cf_J_{joint}_{side}" for side in "LR" for joint in ("ArmUp00", "ArmLow01", "Hand")),
    "lower": tuple(f"cf_J_{joint}_{side}" for side in "LR" for joint in ("LegUp00", "LegLow01", "Foot01")),
    "head": ("cf_J_Head", "N_Face", "N_Neck"),
}
# Fixed ranges, never normalized over a validation batch.
CENTERS = np.array([.64, .55, .28, .64, .46, .65, .37, -.4, .37, .16, .7, .32, .36, .38, .42, .41, .45,
                    .4, .2, .33, .1, .58, .42, .71, .65, .84, .25, .45, .39, .38, .37, .38, .5])
SPREAD = np.array([.22, .12, .28, .19, .15, .12, .12, .19, .12, .12, .21, .14, .18, .11, .12, .16, .12,
                   .12, .58, .16, .32, .13, .17, .34, .14, .21, .31, .14, .16, .14, .12, .14, .12])
# Local joint order follows GROUPS. The two sides share the same set of legal channels.
# Keep these supports aligned with JointCorrections::Affects in the native rig.
SUPPORT = {
    "spine": ((19, 20, 21, 22, 23, 24), (16, 17, 18, 19, 20),
              (1, 2, 3, 4, 5, 6, 7, 8, 12, 13, 14, 15, 29, 32), (10, 11)),
    "upper": ((12, 13, 29, 30), (12, 30, 31), (12, 31)) * 2,
    "lower": ((21, 22, 23, 24, 25, 26, 27), (26, 27, 28), (28,)) * 2,
    "head": ((9,), (9,), (10, 11)),
}
SLIDERS = {name: (0, *sorted(set().union(*rows))) for name, rows in SUPPORT.items()}
GAINS = np.array([.034, .039, .036, .026, .022, .032, .025, .019, .021], "f")
LEVELS = ({8: .46, 4: .54}, {4: .51, 2: .35, 8: .14}, {2: .38, 1: .4, 4: .18, 8: .04}, {1: .72, 2: .21, 4: .07})


def slider_matrix(body, terms):
    values = np.asarray(body, float)
    if values.ndim != 2 or values.shape[1] < len(CENTERS) or not np.isfinite(values).all():
        raise ValueError("Invalid body slider array")
    sliders = np.clip((values[:, :len(CENTERS)] - CENTERS) / SPREAD, -1.55, 1.55)
    return np.column_stack([np.ones(len(values)), sliders[:, terms]]).astype("f")


def symmetry(group):
    width = 9 * len(GROUPS[group])
    if group not in ("upper", "lower"):
        return np.eye(width, dtype="f")
    # Reflect translations as polar vectors, rotation axes as axial vectors.
    # A second, more heavily regularized component can model asymmetric poses.
    identity = np.eye(width // 2, dtype="f")
    mirror = np.diag(np.tile([-1, 1, 1, 1, 1, 1, 1, -1, -1], width // 18)).astype("f")
    return np.block([[identity, .47 * identity], [mirror, -.47 * mirror]])


def channel_mask(group):
    """Accept the intercept and stature everywhere. Other terms are joint-specific."""
    terms = (-1, *SLIDERS[group])
    allowed = [[i <= 0 or i in row for row in SUPPORT[group]] for i in terms]
    return np.repeat(np.asarray(allowed, dtype="f"), 9, axis=1)


def projection(geometry, sliders, mirror, mask=None):
    """Implicit M @ kron(sliders, mirror), with M block diagonal by card."""
    if geometry.shape[1] != sliders.shape[0] * mirror.shape[0]:
        raise ValueError("Expected one joint block per card")
    transpose = geometry.T.tocsr()
    width = sliders.shape[1] * mirror.shape[1]

    if mask is not None and mask.shape != (sliders.shape[1], mirror.shape[1]):
        raise ValueError("Unexpected joint support shape")

    def forward(x):
        theta = x.reshape(sliders.shape[1], -1)
        corrections = sliders @ (theta if mask is None else theta * mask) @ mirror.T
        return geometry @ corrections.ravel()

    def backward(y):
        gradient = (transpose @ y.ravel()).reshape(sliders.shape[0], -1)
        theta = sliders.T @ gradient @ mirror
        return (theta if mask is None else theta * mask).ravel()

    return LinearOperator((geometry.shape[0], width), forward, backward, dtype=np.float32)


def sparsity(x, width, strength=.00047):
    """Smoothed group lasso on the shared influence of each slider."""
    rows = x.reshape(-1, width)
    norm = np.sqrt((rows * rows).sum(axis=1) + .0016)
    return strength * norm.sum(), strength * (rows / norm[:, None]).ravel()


def sample_view(data, group, limit, rng):
    rows, names = data["rows"], data["names"].tolist()
    lookup = {name: i for i, name in enumerate(GROUPS[group])}
    remap = np.array([lookup.get(name, -1) for name in names], dtype="i")
    indices = rows[:, 16:20]
    if not (np.isfinite(indices).all() and np.all(indices >= 0) and np.all(indices < len(names))
            and np.array_equal(indices, indices.astype("i"))):
        raise ValueError("Invalid joint palette index")
    weights = rows[:, 12:16]
    owned = (remap[indices.astype("i")] >= 0) & (weights > .001)
    valid = (owned * weights).sum(axis=1) > .16
    if group == "head":
        valid &= rows[:, 2] != 4
    ids = np.flatnonzero(valid)
    count = len(ids)
    if count < 4:
        return None
    if count > limit:
        ids = np.sort(rng.choice(ids, limit, replace=False))
    matrix = bind_design(rows[ids], data["jac"][ids], remap, data["rest"], data["linear"], None, len(lookup),
                         scales=GAINS, fade=(2.8, 5.15), minimum_weight=.001)
    importance = data["weight"][ids] * min(1, count / 520) ** .77 / len(ids)
    if not (np.all(np.isfinite(matrix.data)) and np.all(np.isfinite(importance)) and np.all(importance > 0)):
        raise ValueError("Invalid projection or sample weights")
    return matrix, importance, ids

def design(items, folder, group, limit, seed):
    blocks, importance, records, families, bodies = [], [], [], [], []
    for item in items:
        path = folder / item["hash"]
        family = fingerprint(item)
        rng = np.random.default_rng(seed ^ int(item["hash"][:8], 16))
        matrices = []
        body = None
        for view in VIEWS:
            with np.load(path / f"{view}.npz", allow_pickle=False) as data:
                if body is not None and not np.array_equal(data["body"], body):
                    raise ValueError(f"Inconsistent sliders in {path}")
                body = data["body"]
                sample = sample_view(data, group, limit, rng)
            if sample is None:
                continue
            matrix, weight, indices = sample
            matrices.append(matrix)
            importance.append(weight)
            records.append((path, view, indices))
            families.extend([family] * len(indices))
        if matrices:
            bodies.append(body)
            blocks.append(sparse.vstack(matrices))
    if not records or len(set(families)) < 4 or len(families) > 1000000:
        raise ValueError(f"Require 4+ visible {group} families and at most one million observations")
    geometry = sparse.block_diag(blocks, format="csr")
    matrix = projection(geometry, slider_matrix(bodies, SLIDERS[group]), symmetry(group), channel_mask(group))
    return matrix, np.concatenate(importance).astype("f"), families, records


def fit(items, folder, group, kernels, limit, seed, iterations):
    mirror = symmetry(group)
    data = design(items, folder, group, limit, seed)
    values, record = fit_design(items, group, kernels, data, seed, .00041, iterations, bound=1.4, stages=LEVELS,
                                penalty=lambda x: sparsity(x, mirror.shape[1]))
    theta = values.reshape(-1, mirror.shape[1]) * channel_mask(group)
    coefficients = (theta @ mirror.T).reshape(len(theta), -1, 9) * GAINS
    record["sliderNorms"] = np.linalg.norm(theta, axis=1).tolist()
    record["terms"] = ["bias", *(f"body{i}" for i in SLIDERS[group])]
    record["parameters"] = {
        term: {name: row.round(5).tolist() for name, row in zip(GROUPS[group], part, strict=True)}
        for term, part in zip(record["terms"], coefficients, strict=True)
    }
    return record


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dataset", type=Path)
    parser.add_argument("fields", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--library", type=Path, required=True, help="built hs2_maker_surface.dll")
    parser.add_argument("--seed", type=int, default=441)
    parser.add_argument("--groups", nargs="+", choices=tuple(GROUPS), default=list(GROUPS))
    parser.add_argument("--limit", type=int, default=525)
    parser.add_argument("--iterations", type=int, default=22)
    parser.add_argument("--probe", type=Path, help="also write a maker_tune spec and test shader")
    parser.add_argument("--source", type=Path, default=Path(__file__).resolve().parents[2] /
                        "src/HS2Manager.NativeRendering/Shaders/Independent.hlsl")
    args = parser.parse_args()
    if not (8 <= args.limit <= 3000 and 1 <= args.iterations <= 150 and args.seed >= 0):
        parser.error("Invalid sample limit, iteration count or seed")
    if args.output.exists() or args.probe and args.output.resolve() in (
            args.probe.resolve(), args.probe.with_suffix(".hlsl").resolve()):
        parser.error("Use separate, new output paths")
    items = cases(args.dataset)
    meta = read(args.fields / "summary.json")
    if set(meta["cards"]) != {item["hash"] for item in items} or any(
            set(row) != set(VIEWS) for row in meta["cards"].values()):
        raise ValueError("Incomplete score fields or dataset mismatch")
    palette = meta["palette"]
    indices = [palette[name] for name in palette]
    if len(indices) != len(set(indices)) or any(type(i) is not int or not 0 <= i < 128 for i in indices):
        raise ValueError("Invalid joint palette")
    kernels = Kernels(args.library)
    held = reserved_families([fingerprint(item) for item in items], args.seed)
    result = {"space": "independent bind pose", "seed": args.seed, "palette": palette,
              "jointCorrection": True, "limit": args.limit, "iterations": args.iterations,
              "holdout": sorted(item["hash"] for item in items if fingerprint(item) in held),
              "groups": {}, "terms": {}}
    for group in dict.fromkeys(args.groups):
        result["terms"].update({f"body{i}": [i, CENTERS[i], 1 / SPREAD[i], 1.55] for i in SLIDERS[group]})
        record = fit(items, args.fields, group, kernels, args.limit, args.seed, args.iterations)
        result["groups"][group] = record
        print(group, record["training"], record["holdout"], flush=True)
    write(args.output, result)
    if args.probe:
        probe_spec(args.probe, args.source, result)


if __name__ == "__main__":
    main()
