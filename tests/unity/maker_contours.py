"""Fit smooth, symmetric cross-sections of the independent mesh from maker_surface score fields.

The coordinate system follows the independent joints, including changes in body proportions.
A parameter is shared by every card, camera and attached mesh. Candidate programs use no
image input. A patch gain only proposes a candidate for maker_tune; it never changes a release.
"""
import argparse
from pathlib import Path

import numpy as np
from scipy import sparse

from maker_dataset import VIEWS, cases, read, write
from maker_surface import Kernels, fit_design
from maker_tune import fingerprint, reserved_families


# Each section is a smooth spatial function with nine knots, split at the front/back of the body.
# A row controls fractional width and displacement in the vertical and depth directions.
KNOTS = 9
ROLES = {"torso": [3, 5, 6], "legs": [3, 5, 6], "sleeves": [3, 5, 6], "hair": [4]}
# Same support and joint frame, separate slider response for a second fit on the residuals.
SECTIONS = {"bodice": "torso", "armhole": "sleeves"}
ROLES.update({key: ROLES[region] for key, region in SECTIONS.items()})
SLIDERS = {
    "height": (0, .64, 2., 1.5, .61),
    "bust": (1, .47, 2., 1.5, .84),
    "rise": (2, .313, 2., 1.5, 1.),
    "spacing": (4, .43, 4., 1.5, .60),
    "tilt": (5, .60, 4., 1.5, .60),
    "width": (16, .35, 3., 1.5, .64),
    "length": (18, .18, 3., 1.3, .70),
    "hips": (22, .44, 2., 1.5, .65),
    "headSize": (9, .16, 6., 1.5, .73),
}
PROFILES = {
    "torso": (("height", "bust", "width"), (.052, .080, .094)),
    "bodice": (("rise", "spacing", "tilt"), (.052, .080, .094)),
    "armhole": (("rise", "length", "height"), (.068, .078, .078)),
    "legs": (("height", "length", "hips"), (.064, .092, .072)),
    "sleeves": (("height", "width"), (.068, .078, .078)),
    "hair": (("height", "headSize"), (.046, .056, .052)),
}


def smooth(low, high, values):
    t = np.clip((values - low) / (high - low), 0, 1)
    return t * t * (3 - 2 * t)


def section(region, points, rest):
    """Return longitudinal position, front fraction, transverse scale and support for each point."""
    region = SECTIONS.get(region, region)
    x, y, z = points.T
    lateral = np.abs(x)
    if region == "hair":
        u, v, w = (points - rest["cf_J_Head"]).T
        v = v - .49
        h = (v + 1.4) / 2.45
        gate = (1 - smooth(1.09, 2.45, abs(u))) * (1 - smooth(1.17, 2.2, abs(w)))
        front, scale = smooth(-.34, .72, w), u
    elif region == "sleeves":
        # Mirror the right arm in the longitudinal coordinate so the two sides share one profile.
        shoulder, hand = rest["cf_J_ArmUp00_L"], rest["cf_J_Hand_L"]
        axis = hand - shoulder
        pos = np.column_stack((lateral, y, z)) - shoulder
        h = (pos @ axis) / max(.01, axis @ axis)
        q = pos - h[:, None] * axis
        gate = (1 - smooth(.46, 1.05, np.linalg.norm(q, axis=1))) * smooth(.78, 1.52, lateral)
        front, scale = smooth(-.34, .36, q[:, 2]), np.sign(x)
    elif region == "legs":
        hip, foot = rest["cf_J_Hips"], rest["cf_J_Foot01_L"]
        h = (y - foot[1]) / max(4., hip[1] - foot[1])
        gate = (1 - smooth(2.24, 3.42, lateral)) * (1 - smooth(1.45, 2.43, abs(z)))
        gate *= smooth(-.13, -.05, h) * (1 - smooth(.97, 1.13, h))
        front, scale = smooth(-.37, .64, z), x / np.sqrt(x * x + .36)
    elif region == "torso":
        hips = rest["cf_J_Hips"][1]
        h = (y - hips) / max(2.7, rest["cf_J_ArmUp00_L"][1] - hips)
        gate = (1 - smooth(1.08, 2.02, lateral)) * (1 - smooth(1.21, 2.19, abs(z)))
        front, scale = smooth(-.47, .52, z), x
    else:
        raise ValueError(region)
    gate *= smooth(-.44, -.25, h) * (1 - smooth(1.02, 1.31, h))
    return h, front, scale, gate


def factors(body, terms):
    values = [1.]
    for term in terms:
        index, center, gain, bound, rate = SLIDERS[term]
        values.append(np.clip((float(body[index]) - center) * gain, -bound, bound) * rate)
    return np.array(values, dtype="f")


def design(region, coordinates, projection, body):
    h, front, scale, gate = coordinates
    terms, scales = PROFILES[region]
    q = (h[:, None] - .01) * 5.65 - (np.arange(KNOTS, dtype="f") - 1)
    knots = np.exp(-1.06 * q * q) * gate[:, None]
    fields = []
    for side in (front, 1 - front):
        for k, units in enumerate(scales):
            amount = side * units
            if k == 0:
                amount *= scale
            fields.append(projection[:, :, k, None] * (amount[:, None] * knots)[:, None, :])
    basis = np.concatenate(fields, axis=2)
    basis[np.abs(basis) < .00038] = 0
    block = sparse.csr_matrix(basis.reshape(len(h) * projection.shape[1], -1))
    return sparse.hstack([block * gain for gain in factors(body, terms)], format="csr")


def collect(items, folder, region, limit, seed):
    matrices, weights, families, records = [], [], [], []
    if not (8 <= limit <= 1800):
        raise ValueError("Use 8 to 1800 observations per view")
    for item in items:
        path = folder / item["hash"]
        rng = np.random.default_rng(seed ^ int(item["hash"][:8], 16))
        for view in VIEWS:
            with np.load(path / (view + ".npz"), allow_pickle=False) as data:
                rows = data["rows"]
                rest = dict(zip(data["names"].tolist(), data["rest"], strict=True))
                coords = section(region, rows[:, 7:10], rest)
                valid = np.isin(rows[:, 2], ROLES[region]) & (coords[3] > .02)
                indices = np.flatnonzero(valid)
                if len(indices) < 3:
                    continue
                if len(indices) > limit:
                    indices = np.sort(rng.choice(indices, limit, replace=False))
                selected = rows[indices]
                joints = selected[:, 16:20].astype("i")
                linear = data["linear"]
                if np.any(joints < 0) or np.any(joints >= len(linear)):
                    raise ValueError("Invalid palette index")
                skin = (linear[joints] * selected[:, 12:16, None, None]).sum(axis=1)
                projection = data["jac"][indices] @ skin
                basis = design(region, tuple(c[indices] for c in coords), projection, data["body"])
                if not np.isfinite(basis.data).all():
                    raise ValueError("Invalid shape derivatives")
                matrices.append(basis)
                records.append((path, view, indices))
                weights.append(data["weight"][indices] * valid.mean() ** .62 / len(indices))
                families.extend([fingerprint(item)] * len(indices))
    if len(set(families)) < 4:
        raise ValueError("Fewer than four packages have enough visible samples")
    return sparse.vstack(matrices, format="csr"), np.concatenate(weights).astype("f"), families, records

def shader(region, palette, coefficients, source):
    """Generate one trusted VS experiment. The input vertices stay in bind space until skinning."""
    terms, _ = PROFILES[region]
    region = SECTIONS.get(region, region)
    keys = ("base", *terms)
    array = np.asarray(coefficients, dtype="f")
    if not np.isfinite(array).all() or array.shape != (len(keys), 2, KNOTS, 3):
        raise ValueError("Invalid contour profile")
    declarations = [
        "cbuffer RegionWeights : register(b2) { float4 gains[32]; };",
        "cbuffer RegionInput : register(b3) { float4 bodyValue[10], faceValue[22], jointWorld[128], jointRest[128]; };",
    ]
    for key, data in zip(keys, array, strict=True):
        # Use indexed float3 constants for each profile, separate from calibration multipliers.
        rows = ["float3(" + ",".join(f"{v:.8f}" for v in a) + ")" for a in data.reshape(-1, 3)]
        declarations.append(f"static const float3 curve_{key}[{2*KNOTS}] = {{" + ",".join(rows) + "};")
    gate = "settings.y == 1" if region == "hair" else "settings.y == 3 || settings.y == 0 || settings.y > 4"
    lines = [f"if ({gate})", "{", "float3 pos = v.p;", "float h, side, lateral, support;"]

    def joint(name):
        i = palette[name]
        if type(i) is not int or not 0 <= i < 128:
            raise ValueError("Invalid palette index")
        return f"jointRest[{i}].xyz"

    if region == "hair":
        lines.extend([
            f"pos -= {joint('cf_J_Head')} + float3(0,.49,0);",
            "h = (pos.y + 1.4) / 2.45;",
            "support = (1-smoothstep(1.09,2.45,abs(pos.x))) * (1-smoothstep(1.17,2.2,abs(pos.z)));",
            "side = smoothstep(-.34,.72,pos.z); lateral = pos.x;",
        ])
    elif region == "sleeves":
        lines.extend([
            "lateral = sign(pos.x); pos.x = abs(pos.x);",
            f"float3 origin = {joint('cf_J_ArmUp00_L')};",
            f"float3 axis = {joint('cf_J_Hand_L')} - origin;",
            "float3 p = pos - origin;",
            "h = dot(p,axis) / max(.01,dot(axis,axis));",
            "p -= h * axis; side = smoothstep(-.34,.36,p.z);",
            "support = (1-smoothstep(.46,1.05,length(p))) * smoothstep(.78,1.52,pos.x);",
        ])
    elif region == "legs":
        lines.extend([
            f"float footY = {joint('cf_J_Foot01_L')}.y;",
            f"h = (pos.y - footY) / max(4.,{joint('cf_J_Hips')}.y - footY);",
            "support = (1-smoothstep(2.24,3.42,abs(pos.x))) * (1-smoothstep(1.45,2.43,abs(pos.z)));",
            "support *= smoothstep(-.13,-.05,h) * (1-smoothstep(.97,1.13,h));",
            "side = smoothstep(-.37,.64,pos.z); lateral = pos.x * rsqrt(pos.x*pos.x + .36);",
        ])
    elif region == "torso":
        lines.extend([
            f"float hipY = {joint('cf_J_Hips')}.y;",
            f"h = (pos.y - hipY) / max(2.7,{joint('cf_J_ArmUp00_L')}.y - hipY);",
            "support = (1-smoothstep(1.08,2.02,abs(pos.x))) * (1-smoothstep(1.21,2.19,abs(pos.z)));",
            "side = smoothstep(-.47,.52,pos.z); lateral = pos.x;",
        ])
    lines.extend(["support *= smoothstep(-.44,-.25,h) * (1-smoothstep(1.02,1.31,h));",
                  "if (support>0) {", "float3 move = 0;"])
    for key in terms:
        i, center, gain, bound, _ = SLIDERS[key]
        slot = f"bodyValue[{i // 4}].{'xyzw'[i % 4]}"
        lines.append(f"float term_{key} = clamp(({slot}-{center})*{gain},-{bound},{bound});")
    lines.extend([f"[unroll] for(int k=0;k<{KNOTS};k++) {{", "float d = (h-.01)*5.65 - (k-1);", "float3 amount = 0;"])
    for i, key in enumerate(keys):
        weight = f"gains[0].{'xyzw'[i]}" + (f" * term_{key}" if i else "")
        lines.append(f"amount += lerp(curve_{key}[k+{KNOTS}],curve_{key}[k],side) * {weight};")
    lines.extend(["move += amount * exp(-1.06*d*d);", "}", "move.x *= lateral;",
                  "f.world += mul(float4(move*support,0),skin).xyz;", "}", "}"])
    anchor = "f.p = mul(float4(f.world, 1), vp);"
    if source.count(anchor) != 1:
        raise ValueError("Expected a single independent vertex projection")
    return "\n".join(declarations) + "\n" + source.replace(anchor, "\n    ".join([*lines, anchor]))


def fit(items, folder, region, kernels, seed, limit, strength, iterations):
    if not (0 < strength < 1 and 1 <= iterations <= 150):
        raise ValueError("Invalid fit controls")
    meta = read(folder / "summary.json")
    if set(meta["cards"]) != {item["hash"] for item in items}:
        raise ValueError("Score fields do not correspond to this card selection")
    design_set = collect(items, folder, region, limit, seed)
    values, report = fit_design(items, region, kernels, design_set, seed, strength, iterations, bound=1.6)
    return profile_result(items, meta["palette"], values, report, region, seed, limit, strength, iterations)


def profile_result(items, palette, values, report, region, seed, limit, strength, iterations):
    terms, scales = PROFILES[region]
    rates = [1., *(SLIDERS[t][4] for t in terms)]
    coefficients = values.reshape(len(rates), 2, 3, KNOTS).transpose(0, 1, 3, 2) * scales
    coefficients *= np.array(rates)[:, None, None, None]
    held = reserved_families([fingerprint(item) for item in items], seed)
    return {**report, "seed": seed, "region": region, "limit": limit, "strength": strength, "iterations": iterations,
            "palette": palette, "terms": ["base", *terms], "coefficients": coefficients.tolist(),
            "holdoutCards": sorted(i["hash"] for i in items if fingerprint(i) in held)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dataset", type=Path)
    parser.add_argument("folder", type=Path, help="output of maker_surface.py prepare")
    parser.add_argument("region", choices=tuple(PROFILES))
    parser.add_argument("output", type=Path)
    parser.add_argument("--library", type=Path, required=True)
    parser.add_argument("--seed", type=int, default=441)
    parser.add_argument("--limit", type=int, default=325)
    parser.add_argument("--strength", type=float, default=.000063)
    parser.add_argument("--iterations", type=int, default=26)
    parser.add_argument("--source", type=Path, default=Path(__file__).resolve().parents[2] /
                        "src/HS2Manager.NativeRendering/Shaders/Independent.hlsl")
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    result = fit(cases(args.dataset), args.folder, args.region, Kernels(args.library),
                 args.seed, args.limit, args.strength, args.iterations)
    write_probe(args, result)


def write_probe(args, result):
    write(args.output / "fit.json", result)
    print(args.region, result["training"], result["holdout"], flush=True)
    if not result["proposeForRendering"]:
        print("Insufficient improvement on independent splits. Keep the original mesh.")
        return
    program = shader(args.region, result["palette"], result["coefficients"], args.source.read_text("utf-8-sig"))
    (args.output / "probe.hlsl").write_text(program, encoding="utf-8")
    spec = {"seed": args.seed, "fitSeed": args.seed, "fitHoldout": result["holdoutCards"],
            "parts": ["hair"] if args.region == "hair" else ["body", "clothes"],
            "source": "probe.hlsl", "entries": ["VS"], "neutral": [],
            "parameters": [{"name": name, "slot": index, "range": [0, 1.65]}
                           for index, name in enumerate(result["terms"])],
            "screen": {"cards": 6, "candidates": 40, "keep": 12, "divide": 2},
            "adaptive": {"rounds": 2, "size": 10, "method": "least-squares"},
            "validate": {"cards": 14, "keep": 2}}
    write(args.output / "probe.json", spec)


if __name__ == "__main__":
    main()
