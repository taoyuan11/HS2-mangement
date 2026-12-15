"""Estimate common garment drape from independent bind geometry and multiview screen residuals.

Layers of one slot share a continuous positional field. A skirt's length, width and train
depth control the response. No package name, card-specific values or image data are
needed by the resulting deformation.
"""

import argparse
from pathlib import Path

import numpy as np
from scipy import sparse

from maker_attachments import outline_loss, ramp
from maker_dataset import VIEWS, cases, read, write
from maker_joint_fit import LEVELS, projection, sparsity
from maker_surface import Kernels, fit_design, palette_inputs
from maker_tune import fingerprint, reserved_families


GROUPS = {
    "skirt": ("clothes", 1, "cf_J_Hips", (.22, .18, .24)),
    "coat": ("clothes", 0, "cf_J_Hips", (.19, .16, .20)),
    "hem": ("clothes", 4, "cf_J_Hips", (.17, .18, .21)),
    "rear": ("hair", 0, "cf_J_Head", (.048, .068, .059)),
    "front": ("hair", 1, "cf_J_Head", (.028, .048, .037)),
}
NAMES = ("bias", "length", "spread", "rear", "front", "asymmetry", "flare", "longTrain")


class InsufficientCoverage(ValueError):
    """Visibility or family coverage is too sparse. Keep this group at baseline."""


def envelope(bounds, pivot, hair):
    low, high = np.asarray(bounds, dtype="f").reshape(2, 3)
    if not (np.all(low <= high) and np.isfinite([low, high, pivot]).all()):
        raise ValueError("Invalid bind bounds")
    fall = pivot[1] - low[1]
    width = (high[0] - low[0]) * .5
    behind, ahead = pivot[2] - low[2], high[2] - pivot[2]
    offset = (high[0] + low[0]) * .5 - pivot[0]
    if hair:
        length = ramp(fall, .8, 4.)
        spread = ramp(width, .91, 1.7)
        rear = ramp(behind, 1., 2.2)
        forward = ramp(ahead, .57, .89)
    else:
        length = ramp(fall, 2.8, 7.6)
        spread = ramp(width, 2.3, 5.)
        rear = ramp(behind, 1.9, 5.1)
        forward = ramp(ahead, 1.2, 2.65)
    return np.array([1., .88 * (length - .52), .85 * (spread - .5), .84 * (rear - .42),
                     .64 * (forward - .45), .66 * np.tanh(offset), .6 * spread * (1 - length),
                     .61 * length * rear], dtype="f")


def surface_field(points, hair):
    """Return an unscaled displacement basis. Keep waist seams fixed as the hem moves."""
    if hair:
        p = (points - [0, .49, 0]) / [1.1, 1.7, 1.1]
        weight = 1 - ramp(np.linalg.norm(p * [.77, .18, .77], axis=1), 2.6, 4.1)
    else:
        p = points / [3.05, 5.6, 3.1]
        skirt = ramp(-points[:, 1], .25, 2.95)
        outside = ramp(np.hypot(points[:, 0], points[:, 2]), 1.47, 3.26)
        weight = skirt * (.14 + .86 * outside)
    x, y, z = (p / np.sqrt(1 + .35 * p ** 2)).T
    features = [np.ones_like(x), x, y, z, .73*x*y, .73*x*z, .73*y*z, .63*(x*x-.36),
                .67*(y*y-.36), .64*(z*z-.36), .48*x*y*z, .46*x*(y*y-.34),
                .46*z*(y*y-.34), .45*y*(x*x-.34), .43*y*(z*z-.34)]
    return (np.stack(features, axis=1) * weight[:, None]).astype("f")


def parameters(rig, meshes, group):
    role, slot, joint, _ = GROUPS[group]
    pivot = next(j["rest"] for j in rig["palette"] if j["name"] == joint)
    slots = [m for m in meshes if m["role"] == role and m["slot"] == slot]
    if not slots:
        return None
    if not any("slotBounds" in m for m in slots):
        if any("bounds" in m for m in slots):
            raise ValueError("Rerender with bind envelopes before fitting garments")
        return None
    if any("slotBounds" not in m for m in slots):
        raise ValueError("Rerender with bind envelopes before fitting garments")
    bounds = slots[0]["slotBounds"]
    if any(m["slotBounds"] != bounds for m in slots):
        raise ValueError("Inconsistent bounds across layers")
    return np.array(pivot, "f"), envelope(bounds, pivot, role == "hair")


def sample(data, rig, meshes, group, limit, rng, outline=False):
    role, slot, joint, scale = GROUPS[group]
    rows, names = data["rows"], data["names"]
    rest, linear, body = palette_inputs(rig, names)
    if (not np.array_equal(data["body"], body) or not np.array_equal(data["linear"], linear)
            or not np.array_equal(data["rest"], rest)):
        raise ValueError("Mismatched pose or rig")
    ids = rows[:, 3].astype("i")
    if (not np.isfinite(rows).all() or np.any(ids < 0) or np.any(ids >= len(meshes))
            or not np.array_equal(ids, rows[:, 3])):
        raise ValueError("Invalid surface mesh IDs")
    selection = np.array([m["role"] == role and m["slot"] == slot for m in meshes])
    selected = selection[ids] & (rows[:, 2] == (4 if role == "hair" else 5))
    if role == "hair":
        root = np.flatnonzero(names == "N_hair_Root")
        masks = [m.get("parameters", {}) for m in meshes]
        locks = np.array([m.get("IndependentLocks", 0) > 0 for m in masks])
        strands = np.array(["IndependentOrnament" not in m for m in masks])
        selected &= (np.isin(rows[:, 16], root) | locks[ids]) & strands[ids]
    take = np.flatnonzero(selected)
    if not len(take):
        return None
    origin = rest[names.tolist().index(joint)]
    basis = surface_field(rows[take, 7:10] - origin, role == "hair")
    active = np.flatnonzero(basis[:, 0] > .053)
    count = len(active)
    if count < 6:
        return None
    if count > limit:
        active = np.sort(rng.choice(active, limit, replace=False))
    keep = take[active]
    idx, blend = rows[keep, 16:20], rows[keep, 12:16]
    if (np.any(idx < 0) or np.any(idx >= len(names)) or np.any(idx != np.trunc(idx)) or
            np.any(blend < 0) or not np.allclose(blend.sum(axis=1), 1, atol=1e-4)):
        raise ValueError("Invalid skinning weights")
    skin = (linear[idx.astype("i")] * blend[:, :, None, None]).sum(1)
    jac = data["jac"][keep] @ skin * np.asarray(scale, "f")
    if outline:
        jac = (jac * data["normals"][keep, :, None]).sum(1, keepdims=True)
        target = data["delta"][keep]
        confidence = data["confidence"][keep] ** 1.27 * min(1., count / 270.) ** .58
    else:
        target = keep
        confidence = data["weight"][keep] * min(1., count / 1200.) ** .67
    a = (jac[:, :, None, :] * basis[active, None, :, None]).reshape(-1, basis.shape[1] * 3)
    a[abs(a) < .001] = 0
    if (not np.isfinite(a).all() or not np.isfinite(confidence).all() or np.any(confidence < 0)
            or not np.isfinite(target).all()):
        raise ValueError("Invalid screen residuals")
    return sparse.csr_matrix(a), confidence / len(keep), target


def design(items, fields, outlines, trials, group, limit, seed):
    patches, edges, settings, records = [], [], [], []
    weights, confidence, distances, families, edge_families = [], [], [], [], []
    for item in items:
        key = item["hash"]
        folder = fields / key
        report = read(trials / (key + ".json"))
        if report["hash"] != key or report["divide"] != 1 or set(report["surfaces"]) != set(VIEWS):
            raise ValueError(f"Mismatched trial for {key}")
        rig, family = report["rig"], fingerprint(item)
        rng = np.random.default_rng(int(key[:8], 16) ^ seed)
        local, outline = [], []
        bind = parameters(rig, report["surfaces"]["front"]["meshes"], group)
        if bind is None:
            continue
        for view in VIEWS:
            meshes = report["surfaces"][view]["meshes"]
            other = parameters(rig, meshes, group)
            if not other or not np.array_equal(other[1], bind[1]):
                raise ValueError("Inconsistent slot geometry across views")
            with np.load(folder / (view + ".npz"), allow_pickle=False) as data:
                row = sample(data, rig, meshes, group, limit, rng)
            if row is None:
                continue
            matrix, weight, indices = row
            local.append(matrix)
            weights.append(weight)
            families.extend([family] * len(weight))
            records.append((folder, view, indices))
            with np.load(outlines / key / (view + ".npz"), allow_pickle=False) as data:
                edge = sample(data, rig, meshes, group, limit // 2, rng, outline=True)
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
            settings.append(bind[1])
    if not distances or len(set(families)) < 4:
        raise InsufficientCoverage("Need signed outlines and at least four visible families")
    if len(families) > 1000000:
        raise ValueError("At most one million samples")
    geometry = np.array(settings, "f")
    identity = np.eye(width, dtype="f")
    patches = projection(sparse.block_diag(patches, format="csr"), geometry, identity)
    edges = projection(sparse.block_diag(edges, format="csr"), geometry, identity)
    return ((patches, np.concatenate(weights), families, records),
            (edges, np.concatenate(confidence), edge_families, np.concatenate(distances)), width)


def solve(items, design_data, group, kernels, seed, iterations, contour, strength, detail):
    samples, (edges, confidence, families, target), width = design_data
    held = reserved_families([fingerprint(item) for item in items], seed)
    training = np.array([family not in held for family in families])
    weights = training * confidence
    if not weights.sum() > 0:
        raise ValueError("No training outlines")
    weights /= weights.sum()

    def regularize(x):
        loss, gradient = outline_loss(x, edges, target, weights, contour)
        penalty, slope = sparsity(x[width:], width, .62 * strength)
        gradient[width:] += slope
        return loss + penalty, gradient

    stages = LEVELS if detail else ({8: 1.}, {8: .6, 4: .4}, {8: .25, 4: .46, 2: .29},
                                    {8: .13, 4: .28, 2: .34, 1: .25})
    x, record = fit_design(items, group, kernels, samples, seed, strength, iterations,
                           bound=1.3, stages=stages, penalty=regularize)
    gains = np.abs(target) - np.abs(edges @ x - target)
    for key, mask in [("training", training), ("holdout", ~training)]:
        record[key]["outlineCount"] = int(mask.sum())
        record[key]["outlineGainPx"] = float(gains[mask].mean()) if mask.any() else None
    coefficients = x.reshape(len(NAMES), width // 3, 3) * GROUPS[group][3]
    record.update({"terms": list(NAMES), "coeff": coefficients.round(6).tolist(),
                   "contour": contour, "strength": strength, "detail": detail})
    return record


def probe_shader(result, source, *, profile=None, allow_unproven=False):
    """Emit shared coefficients and adjustment slots. Exclude rejected fits by default."""
    decl = """cbuffer DrapeStrength : register(b2) { float4 influence[32]; };
cbuffer ShapeInput : register(b3)
{
    float4 bodyValue[10];
    float4 faceValue[22];
    float4 jointWorld[128];
    float4 jointRest[128];
};
"""
    params, code = [], []
    for group, candidates in result["groups"].items():
        role, slot, joint, _ = GROUPS[group]
        hair = role == "hair"
        tag = "settings.y == 1" if hair else "(settings.y == 5 || settings.y == 6)"
        palette = result["palette"]
        if hair:
            # Accessories can reuse a strand material. Only main hair is bound to
            # the independent hair root or created by the procedural strand builder.
            tag += f" && (v.indices.x == {palette['N_hair_Root']} || sampling.w > 0)"
        selected = [(i, r) for i, r in enumerate(candidates) if (profile is None or i == profile)
                    and (allow_unproven or r["proposeForRendering"])]
        if not selected:
            continue
        code.extend([f"if (bindMax.w > 0 && bindMin.w == {slot} && {tag})", "{",
                     f"    float3 origin = jointRest[{palette[joint]}].xyz;",
                     "    float3 p = v.p - origin;",
                     "    float fall = origin.y - bindMin.y;",
                     "    float width = (bindMax.x - bindMin.x) * .5;",
                     "    float behind = origin.z - bindMin.z, ahead = bindMax.z - origin.z;",
                     "    float offset = (bindMax.x + bindMin.x) * .5 - origin.x;"])
        if hair:
            code.extend(["    float drop = smoothstep(.8, 4., fall);",
                         "    float spread = smoothstep(.91, 1.7, width);",
                         "    float rear = smoothstep(1., 2.2, behind);",
                         "    float forward = smoothstep(.57, .89, ahead);",
                         "    p = (p - float3(0, .49, 0)) / float3(1.1, 1.7, 1.1);",
                         "    float fade = 1 - smoothstep(2.6, 4.1, length(p * float3(.77, .18, .77)));"])
        else:
            code.extend(["    float drop = smoothstep(2.8, 7.6, fall);",
                         "    float spread = smoothstep(2.3, 5., width);",
                         "    float rear = smoothstep(1.9, 5.1, behind);",
                         "    float forward = smoothstep(1.2, 2.65, ahead);",
                         "    float fade = smoothstep(.25, 2.95, -p.y) * (.14 + .86 * smoothstep(1.47, 3.26, length(p.xz)));",
                         "    p /= float3(3.05, 5.6, 3.1);"])
        code.extend(["    p = p * rsqrt(1 + .35 * p * p);",
                     "    float x = p.x, y = p.y, z = p.z;",
                     "    float t[8] = {1., .88*(drop-.52), .85*(spread-.5), .84*(rear-.42),",
                     "                  .64*(forward-.45), .66*tanh(offset), .6*spread*(1-drop), .61*drop*rear};",
                     "    float b[15] = {1., x, y, z, .73*x*y, .73*x*z, .73*y*z, .63*(x*x-.36),",
                     "                   .67*(y*y-.36), .64*(z*z-.36), .48*x*y*z, .46*x*(y*y-.34),",
                     "                   .46*z*(y*y-.34), .45*y*(x*x-.34), .43*y*(z*z-.34)};",
                     "    float3 delta = 0;"])
        for index, rec in selected:
            coeff = np.array(rec["coeff"], dtype=float)
            if (rec["terms"] != list(NAMES) or coeff.shape != (8, 15, 3)
                    or not np.isfinite(coeff).all() or abs(coeff).max() > 1):
                raise ValueError("Invalid fitted coefficients")
            k = len(params)
            params.append({"name": f"{group}{index}", "slot": k, "range": [0., 1.3]})
            code.append("    {")
            code.append("        float3 shift = 0;")
            for j, row in enumerate(coeff):
                terms = []
                for u, rgb in enumerate(row):
                    if np.any(rgb):
                        value = ", ".join(f"{x:.6f}" for x in rgb)
                        terms.append(f"b[{u}] * float3({value})")
                if terms:
                    code.append(f"        shift += t[{j}] * (" + " +\n                      ".join(terms) + ");")
            code.append(f"        delta += shift * influence[{k//4}].{'xyzw'[k%4]};")
            code.append("    }")
        code.extend(["    f.world += mul(float4(fade * delta, 0), skin).xyz;", "}"])
    anchor = "f.p = mul(float4(f.world, 1), vp);"
    if not params or source.count(anchor) != 1 or "float4 bindMin, bindMax;" not in source:
        raise ValueError("No supported fits or incompatible independent vertex shader")
    return decl + source.replace(anchor, "\n    ".join(code + [anchor])), params


def probe_spec(output, source, result):
    """Select one proposal per group based only on training patch and outline scores."""
    supported = {}
    for group, candidates in result["groups"].items():
        options = [r for r in candidates if r["proposeForRendering"]]
        if options:
            def merit(r):
                return r["training"]["patchGain"] + .012 * r["training"]["outlineGainPx"]
            supported[group] = [max(options, key=merit)]
    shader = output.with_suffix(".hlsl")
    if shader.resolve() == source.resolve() or shader.exists() or output.exists():
        raise FileExistsError("Choose a new shader and spec location")
    code, params = probe_shader({**result, "groups": supported}, source.read_text("utf-8-sig"))
    output.parent.mkdir(parents=True, exist_ok=True)
    shader.write_text(code, encoding="utf-8")
    write(output, {"seed": result["seed"], "fitSeed": result["seed"], "fitHoldout": result["holdout"],
                   "neutral": [], "slotBounds": True, "source": shader.name, "entries": ["VS"],
                   "parameters": params, "parts": sorted({GROUPS[g][0] for g in supported}),
                   "screen": {"cards": 8, "candidates": 42, "keep": 12, "divide": 2},
                   "adaptive": {"rounds": 2, "size": 12, "method": "least-squares"},
                   "validate": {"cards": 14, "keep": 2}})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("dataset", "fields", "outlines", "trials", "output"):
        parser.add_argument(key, type=Path)
    parser.add_argument("--library", type=Path, required=True)
    parser.add_argument("--shader", type=Path, help="Independent.hlsl for the optional trial spec")
    parser.add_argument("--probe", type=Path, help="write a maker_tune proposal and matching shader")
    parser.add_argument("--groups", nargs="+", choices=tuple(GROUPS), default=list(GROUPS))
    parser.add_argument("--seed", type=int, default=441)
    parser.add_argument("--limit", type=int, default=960)
    parser.add_argument("--iterations", type=int, default=24)
    args = parser.parse_args()
    if bool(args.shader) != bool(args.probe):
        parser.error("Use --shader and --probe together")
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
    result = {"space": "independent bind pose", "seed": args.seed, "limit": args.limit, "skipped": {},
              "palette": summaries[0]["palette"],
              "iterations": args.iterations, "holdout": sorted(i["hash"] for i in items if fingerprint(i) in held),
              "groups": {}}
    for group in dict.fromkeys(args.groups):
        try:
            geometry = design(items, args.fields, args.outlines, args.trials, group, args.limit, args.seed)
            families = set(geometry[0][2])
            if not families.intersection(held) or not families.difference(held):
                raise InsufficientCoverage("Missing observations in training or validation families")
            if not set(geometry[1][2]).difference(held):
                raise InsufficientCoverage("No training outlines")
        except InsufficientCoverage as error:
            result["skipped"][group] = str(error)
            print(group, "skipped", error, flush=True)
            continue
        profiles = []
        for contour, strength, detail in ((.018, .00038, False), (.056, .00048, True), (.004, .00016, True)):
            row = solve(items, geometry, group, kernels, args.seed, args.iterations, contour, strength, detail)
            profiles.append(row)
            print(group, len(profiles), row["training"], row["holdout"], flush=True)
        result["groups"][group] = profiles
    write(args.output, result)
    if args.probe:
        probe_spec(args.probe, args.shader, result)


if __name__ == "__main__":
    main()
