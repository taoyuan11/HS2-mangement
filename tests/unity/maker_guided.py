"""Fit shared corrections from local patches, signed silhouette errors and robust optical flow.

The motion field acts as a confidence-weighted guide in image space. It never
changes the reference images, trial cameras, region masks or acceptance criteria.
"""
import argparse
from pathlib import Path

import numpy as np
from scipy import sparse

from maker_attachments import outline_loss, ramp
from maker_dataset import VIEWS, cases, read, write
from maker_joint_fit import CENTERS, LEVELS, SPREAD, projection, slider_matrix, sparsity
from maker_surface import Kernels, fit_design, palette_inputs
from maker_tune import fingerprint, reserved_families

# (surface label, bind node, local movement scale, body slider indices, face slider indices)
GROUPS = {
    "roots": (4, "N_hair_Root", (.027, .04, .037), (0, 9, 10, 11, 18), (0, 1, 2)),
    "mounted": (4, "N_Head", (.029, .045, .041), (0, 9, 10, 11, 18), (0, 1, 2)),
    "hair": (4, "N_hair_Root", (.03, .047, .045), (0, 9), ()),
}
FACE_CENTERS = np.array([.14, .34, .22])
FACE_SPREAD = np.array([.096, .12, .16])
GAIN = .58


def sliders(rigs, group):
    _, _, _, body, face = GROUPS[group]
    d = slider_matrix([r["body"] for r in rigs], body)
    if face:
        a = np.asarray([r["face"] for r in rigs], dtype="f")
        if a.shape != (len(rigs), 88) or not np.isfinite(a).all():
            raise ValueError("Expected 88 independent facial sliders")
        u = np.clip((a[:, :3] - FACE_CENTERS) / FACE_SPREAD, -1.55, 1.55)
        d = np.column_stack([d, u[:, face]]).astype("f")
    d[:, 1:] *= GAIN
    return d


def features(point):
    """Bounded near-rigid motion around the skull, with a separate nape response."""
    x, y, z = (point / np.sqrt(1 + .29 * point**2)).T
    rise = ramp(point[:, 1], -.74, .63)
    front = ramp(point[:, 2], -.41, .56)
    return np.stack([np.ones_like(x), .76*x, .79*y, .79*z, .45*x*y, .5*x*z, .52*y*z,
                     .51*(x*x-.34), .5*(y*y-.34), .5*(z*z-.34),
                     .64*rise*front, .64*(1-rise)*(1-front)], axis=1)


def sample(data, rig, group, limit, rng, kind):
    tag, joint, scale, _, _ = GROUPS[group]
    rows, names = data["rows"], data["names"]
    if rows.ndim != 2 or rows.shape[1] != 20 or not np.isfinite(rows).all():
        raise ValueError("Invalid independent samples")
    if kind not in ("patch", "motion", "outline"):
        raise ValueError("Unknown observation type")
    if joint not in names:
        return None
    idx = np.flatnonzero(rows[:, 2] == tag)
    if idx.size < 4:
        return None
    rest, linear, body = palette_inputs(rig, names)
    if kind != "motion" and not (np.array_equal(data["rest"], rest) and np.array_equal(data["linear"], linear)
                                 and np.array_equal(data["body"], body)):
        raise ValueError("Inconsistent fields and independent rig")
    joints, weight = rows[idx, 16:20], rows[idx, 12:16]
    if (not np.array_equal(joints.astype(int), joints) or np.any((joints < 0) | (joints >= len(names))) or
            np.any((weight < 0) | (weight > 1.0001)) or not np.allclose(weight.sum(1), 1, atol=1.e-4)):
        raise ValueError("Invalid skinning inputs")
    influence = ((names[joints.astype(int)] == joint) * weight).sum(1)
    origin = next(j["rest"] for j in rig["palette"] if j["name"] == "cf_J_Head")
    point = rows[idx, 7:10] - np.asarray(origin, dtype="f")
    point[:, 1] -= .49
    radius = np.linalg.norm(point * np.array([1., .61, 1.], dtype="f"), axis=1)
    influence *= 1 - ramp(radius, 2.3, 4.7)
    keep = np.flatnonzero(influence > .06)
    count = len(keep)
    if count < 4:
        return None
    if count > limit:
        keep = np.sort(rng.choice(keep, limit, replace=False))
    chosen = idx[keep]
    basis = features(point[keep])
    jac = data["jacobian" if kind == "motion" else "jac"][chosen]
    skin = (linear[joints[keep].astype(int)] * weight[keep, :, None, None]).sum(1)
    slope = (jac @ skin) * np.asarray(scale, dtype="f")
    slope *= influence[keep, None, None]
    if kind == "outline":
        slope = (slope * data["normals"][chosen, :, None]).sum(1, keepdims=True)
        confidence = data["confidence"][chosen] ** 1.38 * min(1, count/190) ** .68
        target = data["delta"][chosen]
    elif kind == "motion":
        # Normalize close and distant views to the same physical movement.
        mag = np.sqrt((jac * jac).sum(2).mean(1))
        factor = 112. / np.clip(mag, 55., 650.)
        slope *= factor[:, None, None]
        target = data["delta"][chosen] * factor[:, None]
        confidence = data["confidence"][chosen] ** 1.55 * min(1, count/670) ** .72
    else:
        target = chosen
        confidence = data["weight"][chosen] * min(1, count/1290) ** .78
    matrix = (slope[:, :, None, :] * basis[:, None, :, None]).reshape(-1, 3*basis.shape[1])
    if (not np.isfinite(matrix).all() or not np.isfinite(confidence).all() or np.any(confidence < 0)
            or not np.isfinite(target).all()):
        raise ValueError("Invalid projection or confidence")
    matrix[np.abs(matrix) < .002] = 0
    return sparse.csr_matrix(matrix), confidence / len(keep), target


def design(items, fields, outlines, motion, trials, group, limit, seed):
    kinds = ("patch", "outline", "motion")
    folders = (fields, outlines, motion)
    blocks, weights, families, targets = ([[], [], []] for _ in range(4))
    width = 3 * features(np.zeros((1, 3), "f")).shape[1]
    rigs = []
    for item in items:
        key, family = item["hash"], fingerprint(item)
        meta = read(trials / (key + ".json"))
        if meta["hash"] != key or meta["divide"] != 1:
            raise ValueError("Only original-resolution calibrated views are supported")
        rng = np.random.default_rng(int(key[:8], 16) ^ seed)
        rig = meta["rig"]
        rigs.append(rig)
        for k, (base, kind) in enumerate(zip(folders, kinds, strict=True)):
            local = []
            for view in VIEWS:
                with np.load(base / key / (view + ".npz"), allow_pickle=False) as data:
                    out = sample(data, rig, group, limit//2 if k else limit, rng, kind)
                if out is None:
                    continue
                matrix, w, target = out
                local.append(matrix)
                weights[k].append(w)
                families[k].extend([family] * len(w))
                targets[k].append((base / key, view, target) if k == 0 else target)
            blocks[k].append(sparse.vstack(local) if local else sparse.csr_matrix((0, width), dtype="f"))
    controls = sliders(rigs, group)
    result = []
    for k in range(3):
        if len(set(families[k])) < 4 or len(families[k]) > 1000000:
            raise ValueError("Require four or more visible families and at most one million samples per objective")
        matrix = projection(sparse.block_diag(blocks[k], format="csr"), controls, np.eye(width, dtype="f"))
        result.append((matrix, np.concatenate(weights[k]), families[k],
                       np.concatenate(targets[k]) if k else targets[k]))
    return result, width


def guidance(x, matrix, target, weight, strength):
    """Smooth vector pseudo-Huber penalty. One confidence applies to both motion components."""
    residual = ((matrix @ x).reshape(-1, 2) - target) / 3.9
    norm = np.sqrt(1. + (residual * residual).sum(1))
    value = strength * (weight @ (norm - 1.))
    gradient = residual * ((strength / 3.9) * weight / norm)[:, None]
    return value, matrix.T @ gradient.ravel()


def fit(items, group, kernels, data, seed, iterations, *, guide=.024, contour=.015, ridge=.00041):
    (samples, edges, flow), width = data
    held = reserved_families([fingerprint(item) for item in items], seed)
    penalties = []
    for (matrix, confidence, families, target), loss, strength, label in [
            (edges, outline_loss, contour, "outline"), (flow, guidance, guide, "motion")]:
        training = np.array([f not in held for f in families])
        weight = confidence * training
        if not weight.sum() > 0:
            raise ValueError("Empty training objective")
        penalties.append((loss, matrix, target, weight/weight.sum(), strength, training, label, confidence))

    def penalty(x):
        value, gradient = sparsity(x, width, .00021)
        for loss, matrix, target, weight, strength, *_ in penalties:
            cost, grad = loss(x, matrix, target, weight, strength)
            value += cost
            gradient += grad
        return value, gradient

    x, record = fit_design(items, group, kernels, samples, seed, ridge, iterations,
                           bound=1.5, stages=LEVELS, penalty=penalty)
    for _, matrix, target, _, _, training, label, confidence in penalties:
        residual = target - (matrix @ x).reshape(target.shape)
        norm = np.abs if target.ndim == 1 else lambda r: np.linalg.norm(r, axis=1)
        gain = norm(target) - norm(residual)
        for key, mask in [("training", training), ("holdout", ~training)]:
            record[key][label + "Count"] = int(mask.sum())
            record[key][label + "Gain"] = (float(np.average(gain[mask], weights=confidence[mask]))
                                            if confidence[mask].sum() else None)
    _, _, scale, body, face = GROUPS[group]
    coeff = x.reshape(-1, width//3, 3) * scale
    coeff[1:] *= GAIN
    record.update(body=list(body), face=list(face), coefficients=coeff.round(7).tolist(),
                  strengths=[guide, contour, ridge])
    # Texture phase and occlusion can bias a local comparison. Only propose tests
    # when the two family splits agree on a signal. A fresh render still has to pass.
    record["proposeForRendering"] = any(
        all((record[split][metric] or 0.) > threshold for split in ("training", "holdout"))
        for metric, threshold in [("patchGain", .00001), ("outlineGain", .01), ("motionGain", .01)])
    return record


def shader_probe(result, source):
    """Emit a shared vertex displacement for the normal trial renderer."""
    palette = result["palette"]
    setup = """cbuffer GuideStrength : register(b2) { float4 influence[32]; };
cbuffer ShapeInput : register(b3) {
    float4 bodyValue[10];
    float4 faceValue[22];
    float4 jointWorld[128];
    float4 jointRest[128];
};
"""
    start = """if (settings.y == 1)
    {
        float3 q = v.p - jointRest[%d].xyz - float3(0,.49,0);
        float fade = 1 - smoothstep(2.3, 4.7, length(q * float3(1,.61,1)));
        float3 r = q * rsqrt(1 + .29*q*q);
        float rise = smoothstep(-.74,.63,q.y);
        float front = smoothstep(-.41,.56,q.z);
        float L[12] = {1, .76*r.x,.79*r.y,.79*r.z,.45*r.x*r.y,.5*r.x*r.z,.52*r.y*r.z,
                       .51*(r.x*r.x-.34),.5*(r.y*r.y-.34),.5*(r.z*r.z-.34),
                       .64*rise*front,.64*(1-rise)*(1-front)};
        float3 offset = 0;""" % palette["cf_J_Head"]
    code, params = [start], []

    def control(field, j, center, spread):
        v = f"{field}Value[{j//4}].{'xyzw'[j%4]}"
        return f"clamp(({v}-({center[j]:.7f}))/{spread[j]:.7f}, -1.55, 1.55)"

    for name, row in result["groups"].items():
        if not row["proposeForRendering"]:
            continue
        k = len(params)
        joint = palette[GROUPS[name][1]]
        params.append({"slot": k, "name": name, "range": [0., 1.6]})
        terms = ["1"] + [control("body", j, CENTERS, SPREAD) for j in row["body"]]
        terms.extend(control("face", j, FACE_CENTERS, FACE_SPREAD) for j in row["face"])
        code.extend(["        {", "            float3 delta = 0;"])
        for term, values in zip(terms, row["coefficients"], strict=True):
            parts = []
            for j, xyz in enumerate(values):
                if max(map(abs, xyz)) > 1.e-6:
                    vec = ", ".join(f"{q:.7f}" for q in xyz)
                    parts.append(f"float3({vec}) * L[{j}]")
            if parts:
                code.append(f"            delta += ({' + '.join(parts)}) * {term};")
        idx = ", ".join([str(joint)] * 4)
        rate = f"influence[{k//4}].{'xyzw'[k%4]}"
        if result.get("filteredOnly"):
            rate += " * (strandResponse.x > 0 && sampling.y > 0 && strandResponse.y < .5 ? 1 : 0)"
        code.extend([f"            offset += delta * {rate} * dot(v.weights, float4(v.indices == uint4({idx})));",
                     "        }"])
    if not params:
        raise ValueError("No proposal improved both splits on a common objective")
    code.extend(["        f.world += mul(float4(fade * offset, 0), skin).xyz;", "    }"])
    marker = "f.p = mul(float4(f.world, 1), vp);"
    if source.count(marker) != 1:
        raise ValueError("Unexpected independent shader layout")
    return setup + source.replace(marker, "\n".join(code) + "\n    " + marker), params


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("dataset", "fields", "outlines", "motion", "trials", "output"):
        parser.add_argument(arg, type=Path)
    parser.add_argument("--library", type=Path, required=True)
    parser.add_argument("--groups", choices=tuple(GROUPS), nargs="+", default=["roots", "mounted"])
    parser.add_argument("--limit", type=int, default=810)
    parser.add_argument("--seed", type=int, default=441)
    parser.add_argument("--iterations", type=int, default=31)
    parser.add_argument("--guide", type=float, default=.066)
    parser.add_argument("--contour", type=float, default=.032)
    parser.add_argument("--ridge", type=float, default=.00087)
    parser.add_argument("--probe", type=Path, help="Emit a maker_tune proposal with VS controls")
    parser.add_argument("--filtered-only", action="store_true", help="Restrict the probe to fine masked hair")
    parser.add_argument("--source", type=Path, default=Path(__file__).resolve().parents[2] /
                        "src/HS2Manager.NativeRendering/Shaders/Independent.hlsl")
    args = parser.parse_args()
    if not (8 <= args.limit <= 3000 and 1 <= args.iterations <= 150 and args.seed >= 0
            and 0 <= args.guide <= 1 and 0 <= args.contour <= 1 and 0 < args.ridge < 1):
        parser.error("Invalid sample limit, seed, iteration count or penalty")
    targets = [args.output]
    if args.probe:
        targets.extend([args.probe, args.probe.with_suffix(".hlsl")])
    if any(p.exists() for p in targets) or len(set(p.resolve() for p in targets)) != len(targets):
        parser.error("Choose separate new output paths")
    items = cases(args.dataset)
    reports = [read(folder / "summary.json") for folder in (args.fields, args.outlines, args.motion)]
    for cards in (reports[0]["cards"], reports[1]["cards"], reports[2]):
        if set(cards) != {item["hash"] for item in items} or any(set(v) != set(VIEWS) for v in cards.values()):
            raise ValueError("Incomplete fields or wrong cards")
    if reports[0]["palette"] != reports[1]["palette"]:
        raise ValueError("Inconsistent independent rig")
    kernels = Kernels(args.library)
    held = reserved_families([fingerprint(item) for item in items], args.seed)
    result = {"space": "independent bind pose", "palette": reports[0]["palette"], "seed": args.seed,
              "limit": args.limit, "iterations": args.iterations, "groups": {}, "filteredOnly": args.filtered_only,
              "holdout": sorted(item["hash"] for item in items if fingerprint(item) in held)}
    for group in dict.fromkeys(args.groups):
        inputs = design(items, args.fields, args.outlines, args.motion, args.trials, group, args.limit, args.seed)
        row = fit(items, group, kernels, inputs, args.seed, args.iterations,
                  guide=args.guide, contour=args.contour, ridge=args.ridge)
        result["groups"][group] = row
        print(group, row["training"], row["holdout"], flush=True)
        del inputs
    write(args.output, result)
    if args.probe:
        code, params = shader_probe(result, args.source.read_text(encoding="utf-8"))
        shader = args.probe.with_suffix(".hlsl")
        shader.parent.mkdir(parents=True, exist_ok=True)
        shader.write_text(code, encoding="utf-8")
        write(args.probe, {"seed": args.seed, "fitSeed": args.seed, "fitHoldout": result["holdout"],
                           "neutral": [], "source": shader.name, "entries": ["VS"], "parameters": params,
                           "parts": ["hair", "head"], "screen": {"cards": 7, "candidates": 38,
                           "keep": 10, "divide": 2}, "validate": {"cards": 16, "keep": 2}})


if __name__ == "__main__":
    main()
