"""Propose common bind-space corrections from multi-scale screenshot errors.

The trial executable supplies only its own palette, sliders and visible surface samples.
Reference images are used solely for local comparisons. No camera changes or image warps
are applied to validation renders. The output contains shared coefficients, not per-card
adjustments. Always render and compare the proposed parameters before using them.
"""

import argparse
import ctypes
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np
from PIL import Image
from scipy import sparse
from scipy.optimize import minimize

from maker_dataset import VIEWS, cases, digest, read, write
from maker_motion import load_surface
from maker_tune import fingerprint, reserved_families

RADII = {1: 17, 2: 15, 4: 12, 8: 10}
GROUPS = {
    "torso": (("cf_J_Hips", "cf_J_Spine01", "cf_J_Spine02"), ("bias", "height", "waistHeight")),
    "arms": (tuple(f"cf_J_{joint}_{side}" for side in ("L", "R") for joint in ("ArmUp00", "ArmLow01", "Hand")),
             ("bias", "height")),
    "legs": (tuple(f"cf_J_{joint}_{side}" for side in ("L", "R") for joint in ("LegUp00", "LegLow01", "Foot01")),
             ("bias", "height")),
    "neck": (("cf_J_Neck",), ("bias", "height", "headSize")),
    "head": (("cf_J_Head",), ("bias", "height", "headSize")),
    "ornament": (("N_Head",), ("bias", "height", "headSize")),
}
SLIDERS = {"height": (0, .64, 2., 1.5), "headSize": (9, .16, 6., 1.5), "waistHeight": (18, .18, 3., 1.3)}
SCALES = np.array([.048, .045, .053, .032, .024, .039, .019, .02, .015], dtype="f")


class Kernels:
    """Load the explicit test library, never a runtime binary in a card directory."""

    def __init__(self, library):
        dll = ctypes.CDLL(str(library.resolve(strict=True)))
        pointer, integer = ctypes.c_void_p, ctypes.c_int
        self.compare = dll.ComparePatches
        self.compare.argtypes = [pointer, pointer, integer, integer, integer, pointer, integer, pointer]
        self.compare.restype = integer
        self.interpolate = dll.EvaluatePatches
        self.interpolate.argtypes = [integer, integer, pointer, pointer, pointer, pointer]
        self.interpolate.restype = integer

    def patches(self, source, target, xy, radius):
        import cv2

        if (source.shape != target.shape or source.ndim != 2 or xy.shape != (len(xy), 2)
                or not 1 <= len(xy) <= 1000000 or not 2 <= radius <= 64):
            raise ValueError("Invalid patch input")
        margin = radius + 6
        images = [cv2.copyMakeBorder(im.astype("f", copy=False), margin, margin, margin, margin, cv2.BORDER_REFLECT)
                  for im in (source, target)]
        a, b = [np.ascontiguousarray(im, dtype="f") for im in images]
        centers = np.ascontiguousarray(np.rint(xy) + margin, dtype="i")
        out = np.empty((len(centers), radius * 2 + 1, radius * 2 + 1), dtype="u1")
        if not self.compare(a.ctypes.data, b.ctypes.data, a.shape[1], a.shape[0], len(centers),
                            centers.ctypes.data, radius, out.ctypes.data):
            raise ValueError("Out-of-bounds patch center or invalid dimensions")
        return out

    def evaluate(self, volume, xy):
        if (volume.ndim != 3 or volume.shape[1] != volume.shape[2] or volume.dtype != np.uint8
                or not volume.flags.c_contiguous or xy.shape != (len(volume), 2)):
            raise ValueError("Invalid score volume or projection")
        xy = np.ascontiguousarray(xy, dtype="f")
        scores, gradients = np.empty(len(xy), "f"), np.empty_like(xy)
        if not self.interpolate(len(volume), volume.shape[1], volume.ctypes.data, xy.ctypes.data,
                                scores.ctypes.data, gradients.ctypes.data):
            raise ValueError("Invalid projection values or score volume dimensions")
        return scores, gradients


def palette_inputs(rig, names):
    # Secondary joints are local to a single renderer. Their names link the actual
    # skinning sample to its rest transform without reserving a shared shader index.
    joints = [*rig["palette"], *rig.get("secondary", [])]
    index = {j["name"]: j for j in joints}
    if len(index) != len(joints) or not set(names).issubset(index):
        raise ValueError("Sample joints do not match the independent palette")
    ordered = [index[name] for name in names]
    rest = np.array([j["rest"] for j in ordered], dtype="f")
    linear = np.array([j["linear"] for j in ordered], dtype="f")
    body = np.asarray(rig["body"], dtype="f")
    if (rest.shape != (len(names), 3) or linear.shape != (len(names), 3, 3) or body.shape != (40,)
            or not all(np.isfinite(a).all() for a in (rest, linear, body))):
        raise ValueError("Invalid independent skinning data")
    return rest, linear, body


def prepare_card(item, trials, output, kernels, limit, seed):
    import cv2

    key = item["hash"]
    source, reference = trials / key, Path(item["reference"])
    fixture = read(reference / "fixture.json")
    report = read(trials / (key + ".json"))
    if (report["hash"] != key or report["divide"] != 1 or set(report["surfaces"]) != set(VIEWS)
            or [fixture["Width"], fixture["Height"]] != item["size"] or fixture["CardHash"].upper() != key):
        raise ValueError("Full-size matching surface data required")
    rng = np.random.default_rng(seed ^ int(key[:8], 16))
    target = output / key
    target.mkdir(parents=True, exist_ok=True)
    counts = {}
    for camera in fixture["Views"]:
        view = camera["Name"]
        meta = report["surfaces"][view]
        rows, xy, jac, _ = load_surface(source, view, meta, camera, item["size"])
        if not len(rows):
            raise ValueError("No visible independent surface samples")
        names = [j["name"] for j in meta["joints"]]
        rest, linear, body = palette_inputs(report["rig"], names)
        file = view + ".png"
        if digest(reference / file) != item["referenceHashes"][file]:
            raise ValueError(f"Reference changed for {key} {view}")
        images = []
        for path in (source / "0" / file, reference / file):
            with Image.open(path) as image:
                if list(image.size) != item["size"]:
                    raise ValueError(f"Incorrect dimensions for {path}")
                images.append(cv2.cvtColor(np.asarray(image.convert("RGB")), cv2.COLOR_RGB2GRAY).astype("f"))
        preview, original = images
        # Oversample informative edges while retaining large smooth surfaces. Keep inverse
        # sampling weights so richly textured costumes do not dominate the whole fit.
        variance = cv2.sqrBoxFilter(preview, -1, (7, 7)) - cv2.blur(preview, (7, 7)) ** 2
        contrast = np.sqrt(np.maximum(cv2.blur(variance, (7, 7)), 0))[xy[:, 1], xy[:, 0]]
        weight = (np.minimum(contrast, 39) + 5) ** .6
        if len(xy) > limit:
            indices = np.sort(rng.choice(len(xy), limit, p=weight / weight.sum(), replace=False))
            rows, xy, jac = rows[indices], xy[indices], jac[indices]
            weight = weight.mean() / weight[indices]
        else:
            weight = np.ones(len(rows), "f")
        for level, radius in RADII.items():
            if level != 1:
                preview, original = cv2.pyrDown(preview), cv2.pyrDown(original)
            field = kernels.patches(preview, original, xy / level, radius)
            np.save(target / f"{view}-{level}.npy", field)
        np.savez(target / f"{view}.npz", rows=rows, jac=jac.astype("f"), weight=weight, names=names, rest=rest,
                 linear=linear, body=body)
        counts[view] = len(rows)
    return key, counts, {j["name"]: i for i, j in enumerate(report["rig"]["palette"])}


def prepare(items, trials, output, kernels, limit=2850, seed=441, jobs=2):
    import cv2

    if not (64 <= limit <= 12000 and 1 <= jobs <= 16):
        raise ValueError("Choose 64 to 12000 samples per view and 1 to 16 jobs")
    cv2.setNumThreads(1)
    output.mkdir(parents=True, exist_ok=False)
    with ThreadPoolExecutor(jobs) as pool:
        counts, palette = {}, {}
        prepare_one = lambda item: prepare_card(item, trials, output, kernels, limit, seed)
        for key, record, bindings in pool.map(prepare_one, items):
            counts[key] = record
            for joint, index in bindings.items():
                if palette.setdefault(joint, index) != index:
                    raise ValueError("Inconsistent independent palette across trials")
            print(f"{len(counts)}/{len(items)}  {key}", flush=True)
    write(output / "summary.json", {"seed": seed, "limit": limit, "cards": counts, "palette": palette})


def factors(body, terms):
    values = {"bias": 1.0}
    for term, (index, center, gain, bound) in SLIDERS.items():
        values[term] = np.clip((float(body[index]) - center) * gain, -bound, bound)
    return np.asarray([values[term] for term in terms], dtype="f")


def bind_design(rows, jac, remap, rest, linear, coefficients, joint_count, *, scales=SCALES, fade=None,
                minimum_weight=.008):
    """Derivative of screen positions with respect to shared bind-space changes.

    For rest position p, a joint contributes its skin weight times translation,
    diagonal stretch applied to p-origin, and rotation vector crossed with p-origin.
    Skinning is applied after the blended adjustment, including at mesh seams.
    """
    weights, joints = rows[:, 12:16], rows[:, 16:20].astype("i")
    if np.any(joints < 0) or np.any(joints >= len(remap)):
        raise ValueError("Out-of-range palette index")
    owner = remap[joints]
    row, entry = np.nonzero((owner >= 0) & (weights > minimum_weight))
    axes = owner[row, entry]
    p = rows[row, 7:10] - rest[joints[row, entry]]
    skin = np.sum(linear[joints] * weights[:, :, None, None], axis=1)
    projection = (jac @ skin)[row]
    basis = np.concatenate([projection, projection * p[:, None], np.cross(p[:, None], projection)], axis=2)
    strength = weights[row, entry]
    if fade:
        inner, outer = fade
        t = np.clip((outer - np.linalg.norm(p, axis=1)) / (outer - inner), 0, 1)
        strength = strength * t * t * (3 - 2 * t)
    basis *= strength[:, None, None] * scales
    axes_count = projection.shape[1]
    ri = row[:, None, None] * axes_count + np.arange(axes_count)[None, :, None]
    ci = axes[:, None, None] * 9 + np.arange(9)[None, None, :]
    indices = np.broadcast_to(ri, basis.shape).ravel(), np.broadcast_to(ci, basis.shape).ravel()
    matrix = sparse.coo_matrix((basis.ravel(), indices), shape=(axes_count * len(rows), joint_count * 9)).tocsr()
    if coefficients is None:
        matrix.eliminate_zeros()
        return matrix
    return sparse.hstack([matrix * factor for factor in coefficients], format="csr")


def samples(items, folder, group, limit, seed):
    joints, terms = GROUPS[group]
    lookup = {name: i for i, name in enumerate(joints)}
    matrices, weights, families, records = [], [], [], []
    for item in items:
        path = folder / item["hash"]
        family = fingerprint(item)
        rng = np.random.default_rng(seed ^ int(item["hash"][:8], 16))
        for view in VIEWS:
            with np.load(path / (view + ".npz"), allow_pickle=False) as data:
                rows = data["rows"]
                remap = np.array([lookup.get(name, -1) for name in data["names"].tolist()], dtype="i")
                owner = rows[np.arange(len(rows)), 16 + rows[:, 12:16].argmax(1)].astype("i")
                valid = remap[owner] >= 0
                if group == "head":
                    valid &= np.isin(rows[:, 2], [1, 2, 7])
                if group == "ornament":
                    valid &= rows[:, 2] == 6
                indices = np.flatnonzero(valid)
                if len(indices) < 3:
                    continue
                if len(indices) > limit:
                    indices = np.sort(rng.choice(indices, limit, replace=False))
                records.append((path, view, indices))
                matrices.append(bind_design(rows[indices], data["jac"][indices], remap, data["rest"], data["linear"],
                                            factors(data["body"], terms), len(joints)))
                weights.append(data["weight"][indices] * valid.mean() ** .66 / len(indices))
                families.extend([family] * len(indices))
    if not records or len(set(families)) < 4:
        raise ValueError(f"At least four distinct packages with visible {group} samples are needed")
    if len(families) > 1000000:
        raise ValueError("Reduce the sample limit to stay below one million observations per group")
    return sparse.vstack(matrices, format="csr"), np.concatenate(weights).astype("f"), families, records


def optimize(matrix, weights, fields, kernels, strength, iterations, bound=None, *, stages=None, penalty=None):
    """Coarse to fine optimization of a common set of joint parameters."""
    weights = np.asarray(weights / weights.sum(), dtype="f")
    transpose = matrix.T.tocsr() if sparse.issparse(matrix) else matrix.T
    if stages is None:
        stages = ({8: 1.}, {4: .68, 8: .32}, {2: .58, 4: .3, 8: .12}, {1: .54, 2: .25, 4: .14, 8: .07})
    parameters = np.zeros(matrix.shape[1])
    bounds = None if bound is None else [(-bound, bound)] * parameters.size
    trace = []

    def score(values, level_weights):
        xy = (matrix @ values.astype("f")).reshape(-1, 2)
        value = np.zeros(len(xy), "f")
        gradient = np.zeros_like(xy)
        for level, power in level_weights.items():
            val, grad = kernels.evaluate(fields[level], xy / level)
            value += val * power
            gradient += grad * (power / level)
        return value, gradient

    for level_weights in stages:
        def objective(x):
            value, gradient = score(x, level_weights)
            loss = strength * .5 * (x @ x) - weights @ value
            derivative = strength * x - transpose @ (gradient * weights[:, None]).ravel()
            if penalty:
                cost, grad = penalty(x)
                loss += cost
                derivative += grad
            return float(loss) * 1000, derivative * 1000

        # A constrained step can be rejected at a finer scale. Always compare against
        # both the previous iterate and no correction before advancing to the next stage.
        fit = minimize(objective, parameters, jac=True, method="L-BFGS-B", bounds=bounds,
                       options={"ftol": 1e-8, "maxiter": iterations, "maxls": 14})
        candidates = [np.zeros_like(parameters), parameters]
        if np.isfinite(fit.x).all() and np.isfinite(fit.fun):
            candidates.append(fit.x)
        parameters = min(candidates, key=lambda x: objective(x)[0])
        trace.append({"step": min(level_weights), "iterations": int(fit.nit), "evaluations": int(fit.nfev),
                      "accepted": parameters is fit.x, "termination": str(fit.message)})
    gain = score(parameters, stages[-1])[0] - score(np.zeros_like(parameters), stages[-1])[0]
    return parameters, gain, trace


def fit_group(items, folder, group, kernels, limit=600, seed=441, strength=.00032, iterations=24):
    if not (8 <= limit <= 3000 and 0 < strength < 1 and 1 <= iterations <= 150):
        raise ValueError("Invalid sample limit, regularization or iteration count")
    design = samples(items, folder, group, limit, seed)
    values, record = fit_design(items, group, kernels, design, seed, strength, iterations)
    joints, terms = GROUPS[group]
    values = values.reshape(len(terms), len(joints), 9) * SCALES
    record["parameters"] = {term: {name: row.tolist() for name, row in zip(joints, part, strict=True)}
                            for term, part in zip(terms, values, strict=True)}
    return record


def fit_design(items, group, kernels, design, seed, strength, iterations, bound=None, *, stages=None, penalty=None):
    """Fit a projected shape basis and test it on entire unseen MOD families."""
    matrix, weight, families, records = design
    held = reserved_families([fingerprint(item) for item in items], seed)
    training = np.array([family not in held for family in families])
    if not training.any() or training.all():
        raise ValueError(f"Insufficient {group} coverage on the selected split")
    fields = {}
    for level, radius in RADII.items():
        field = np.empty((len(weight), 2 * radius + 1, 2 * radius + 1), "u1")
        cursor = 0
        for path, view, indices in records:
            volume = np.load(path / f"{view}-{level}.npy", mmap_mode="r", allow_pickle=False)
            if volume.dtype != np.uint8 or volume.shape[1:] != field.shape[1:]:
                raise ValueError("Wrong patch volume format")
            field[cursor:cursor + len(indices)] = volume[indices]
            cursor += len(indices)
        fields[level] = field
        if cursor != len(weight):
            raise ValueError("Incomplete patch volume")
    values, gain, trace = optimize(matrix, weight * training, fields, kernels, strength, iterations, bound,
                                   stages=stages, penalty=penalty)

    def report(mask):
        return {"families": len({f for i, f in enumerate(families) if mask[i]}), "samples": int(mask.sum()),
                "patchGain": float(np.average(gain[mask], weights=weight[mask]))}

    train, test = report(training), report(~training)
    return values, {"training": train, "holdout": test, "trace": trace,
                    "proposeForRendering": train["patchGain"] > 0 and test["patchGain"] > 0}


def shader_probe(result, shader_text):
    """Expose one influence per group for the real renderer. No screenshot data goes into a shader."""
    supported = {g: record for g, record in result["groups"].items() if record["proposeForRendering"]}
    if not supported:
        raise ValueError("No groups improved both splits. Keep the baseline.")
    declaration = """cbuffer SurfaceWeights : register(b2) { float4 influence[32]; };
cbuffer ShapeInput : register(b3)
{
    float4 bodyValue[10];
    float4 faceValue[22];
    float4 jointWorld[128];
    float4 jointRest[128];
};
"""
    correction = result.get("jointCorrection", False)
    code = ["float bias = 1;"]
    for name, (index, center, gain, bound) in result.get("terms", SLIDERS).items():
        expr = f"bodyValue[{index // 4}].{'xyzw'[index % 4]}"
        code.append(f"float {name} = clamp(({expr} - {center}) * {gain}, -{bound}, {bound});")
    code.extend(["float3 delta = 0, dn = 0;", "[loop] for (uint k = 0; k < 4; ++k)", "{",
                 "    if (v.weights[k] <= 0) continue;", "    uint j = v.indices[k];",
                 "    float3 shift = 0, stretch = 0, tilt = 0;", "    float rate = 0;", "    switch (j)", "    {"])
    params = []
    for i, (group, record) in enumerate(supported.items()):
        if correction:
            joints, terms = record["parameters"]["bias"], record["terms"]
        else:
            joints, terms = GROUPS[group]
        params.append({"name": group, "slot": i, "range": [0, 1.7]})
        for joint in joints:
            code.append(f"    case {result['palette'][joint]}:")
            rate = f"influence[{i // 4}].{'xyzw'[i % 4]}"
            if group == "ornament":
                rate += " * (settings.y == 0 ? 1 : 0)"
            if group == "head" and not correction:
                rate += " * (settings.y >= 2 && settings.y <= 4 ? 1 : 0)"
            code.append(f"        rate = {rate};")
            for k, variable in enumerate(("shift", "stretch", "tilt")):
                pieces = []
                for term in terms:
                    numbers = record["parameters"][term][joint][3 * k:3 * k + 3]
                    text = ", ".join(f"{x:.8f}" for x in numbers)
                    pieces.append(f"float3({text}) * {term}")
                code.append(f"        {variable} = " + " + ".join(pieces) + ";")
            code.append("        break;")
    code.extend(["    default: break;", "    }", "    float3 p = v.p - jointRest[j].xyz;"])
    if correction:
        code.extend(["    shift = clamp(rate * shift, -.101, .101);",
                     "    stretch = clamp(rate * stretch, -.086, .086);",
                     "    tilt = clamp(rate * tilt, -.061, .061);",
                     "    rate = 1 - smoothstep(2.8, 5.15, length(p));"])
    code.extend(["    float weight = rate * v.weights[k];",
                 "    delta += weight * (shift + stretch * p + cross(tilt, p));",
                 "    dn += weight * (cross(tilt, v.normal) - stretch * v.normal);", "}",
                 "f.world += mul(float4(delta, 0), skin).xyz;", "f.normal += mul(float4(dn, 0), skin).xyz;"])
    anchor = "f.p = mul(float4(f.world, 1), vp);"
    if shader_text.count(anchor) != 1:
        raise ValueError("Expected the independent vertex projection")
    return declaration + shader_text.replace(anchor, "\n    ".join([*code, anchor])), params


def probe_spec(output, source, result):
    code, params = shader_probe(result, source.read_text("utf-8-sig"))
    shader = output.with_suffix(".hlsl")
    if shader.resolve() == source.resolve() or shader.exists() or output.exists():
        raise FileExistsError("Write the calibration spec and shader to a new location")
    output.parent.mkdir(parents=True, exist_ok=True)
    shader.write_text(code, encoding="utf-8")
    limbs = set(result["groups"]).intersection({"arms", "legs", "torso", "spine", "upper", "lower"})
    write(output, {"seed": result["seed"], "fitSeed": result["seed"], "fitHoldout": result["holdout"],
                   "neutral": [],
                   "source": shader.name, "entries": ["VS"], "parameters": params,
                   "parts": ["body", "clothes"] if limbs else ["head", "accessory", "eyes"],
                   "screen": {"cards": 6, "candidates": 40, "keep": 12, "divide": 2},
                   "adaptive": {"rounds": 2, "size": 10, "method": "least-squares"},
                   "validate": {"cards": 14, "keep": 2}})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dataset", type=Path)
    parser.add_argument("folder", type=Path, help="local score fields, separate from all render folders")
    parser.add_argument("--library", type=Path, required=True, help="built hs2_maker_surface.dll")
    parser.add_argument("--seed", type=int, default=441)
    actions = parser.add_subparsers(dest="action", required=True)
    build = actions.add_parser("prepare")
    build.add_argument("trials", type=Path)
    build.add_argument("--limit", type=int, default=2850)
    build.add_argument("--jobs", type=int, default=2)
    fit = actions.add_parser("fit")
    fit.add_argument("output", type=Path)
    fit.add_argument("--groups", nargs="+", choices=tuple(GROUPS), default=["torso", "arms", "legs", "neck"])
    fit.add_argument("--limit", type=int, default=600)
    fit.add_argument("--strength", type=float, default=.00032)
    fit.add_argument("--iterations", type=int, default=24)
    fit.add_argument("--probe", type=Path, help="also write a maker_tune spec and test shader")
    fit.add_argument("--source", type=Path, default=Path(__file__).resolve().parents[2] /
                     "src/HS2Manager.NativeRendering/Shaders/Independent.hlsl")
    args = parser.parse_args()
    items, kernels = cases(args.dataset), Kernels(args.library)
    if args.action == "prepare":
        prepare(items, args.trials, args.folder, kernels, args.limit, args.seed, args.jobs)
        return
    meta = read(args.folder / "summary.json")
    summary = meta["cards"]
    if set(summary) != {item["hash"] for item in items} or any(set(row) != set(VIEWS) for row in summary.values()):
        raise ValueError("Incomplete score fields or dataset mismatch")
    result = {"space": "independent bind pose", "terms": SLIDERS, "seed": args.seed, "limit": args.limit,
              "strength": args.strength, "iterations": args.iterations, "groups": {}}
    held = reserved_families([fingerprint(item) for item in items], args.seed)
    result["holdout"] = sorted(item["hash"] for item in items if fingerprint(item) in held)
    result["palette"] = meta["palette"]
    for group in args.groups:
        record = fit_group(items, args.folder, group, kernels, args.limit, args.seed, args.strength, args.iterations)
        result["groups"][group] = record
        print(group, record["holdout"], flush=True)
    write(args.output, result)
    if args.probe:
        probe_spec(args.probe, args.source, result)


if __name__ == "__main__":
    main()
