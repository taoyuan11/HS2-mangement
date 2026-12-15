"""Fit shared surface responses to sparse local comparisons and propose a shader experiment.

This is a training objective for screening, not the acceptance score. It samples a 3x3
lattice on each surface and estimates first-order lighting derivatives. Camera, geometry,
visibility and the official dense 7x7 scoring path are never modified.
"""
import argparse
from pathlib import Path

import numpy as np
from PIL import Image
from scipy.optimize import minimize

from maker_dataset import VIEWS, cases, digest, read, write
from maker_diagnostics import labels
from maker_material import NAMES, SOURCE, layer, verify
from maker_tune import fingerprint, reserved_families

SURFACES = {
    "clothes": (5, 6, "settings.y == 6"),
    "accessory": (6, 0, "settings.y == 0"),
    "hair": (4, 1, "hair"),
    "head": (1, 3, "skin && settings.w == 2"),
    "body": (3, 3, "skin && settings.w != 2")
}


def read_rgb(path):
    with Image.open(path) as image:
        return np.asarray(image.convert("RGB"))


def smooth(a, b, t):
    t = np.clip((t - a) / (b - a), 0., 1.)
    return t * t * (3. - 2. * t)


def linear(rgb):
    value = rgb.astype("f") / 255.
    return np.where(value <= .04045, value / 12.92, ((value + .055) / 1.055) ** 2.4)


def residual(target, estimate, weights, mae, contrast):
    """Objective and analytic derivative over sampled windows. Keep the colour loss at the centre."""
    u, v = estimate.mean(1), target.mean(1)
    a, b = estimate - u[:, None, :], target - v[:, None, :]
    var = np.sum(a * a, 1) / 8
    ref_var = np.sum(b * b, 1) / 8
    covariance = np.sum(a * b, 1) / 8
    tone_den = u*u + v*v + .0001
    shape_den = var + ref_var + .0009
    luminance = (2*u*v + .0001) / tone_den
    shape = (2*covariance + .0009) / shape_den
    loss = 1 - luminance * shape
    level = (v - luminance * u) * ((2/9) * shape / tone_den)
    edge = .25 * luminance / shape_den
    grad = -level[:, None, :] - (b - a * shape[:, None, :]) * edge[:, None, :]
    error = estimate[:, 4] - target[:, 4]
    dist = np.sqrt(error*error + .0022)
    loss += mae * dist
    grad[:, 4] += mae * error / dist
    sigma = np.sqrt(var + .0009)
    delta = sigma - np.sqrt(ref_var + .0009)
    texture = np.sqrt(delta*delta + .0004)
    loss += contrast * texture
    grad += a * (contrast * .125 * delta / (texture * sigma))[:, None, :]
    clip = np.maximum(estimate - .99, 0.) + np.minimum(estimate - .003, 0.)
    loss += 2.2 * np.mean(clip * clip, 1)
    grad += 2.2 * (2/9) * clip
    return np.sum(loss * weights[:, None]) / 3, grad * weights[:, None, None] / 3


def sparse_response(features, effects, terms, strength=.00021):
    """Forward selection of a compact common response with a regularized normal equation."""
    if not (0 < terms <= features.shape[1] and np.isfinite(features).all() and np.isfinite(effects).all()):
        raise ValueError("Invalid features or term limit")
    covariance = features.T @ features / len(features) + np.eye(features.shape[1]) * strength
    projection = features.T @ effects / len(features)
    chosen = []
    for _ in range(terms):
        best = float("inf")
        for i in range(features.shape[1]):
            if i in chosen:
                continue
            columns = chosen + [i]
            rhs = projection[columns]
            coeff = np.linalg.solve(covariance[np.ix_(columns, columns)], rhs)
            cost = -(coeff * rhs).sum()
            if cost < best:
                best, index, solution = cost, i, coeff
        chosen.append(index)
    result = np.zeros_like(projection)
    result[chosen] = solution
    return result


def neighborhood(info, key, view, probes, rendered, source, step, count, rng):
    """Use original pixels for the centre and eight neighbours, without geometric alignment."""
    path = rendered / key
    grid = info["probes"][view]
    actual = read_rgb(path / (view + ".png"))
    image = read_rgb(source / (view + ".png"))
    if actual.shape != image.shape:
        raise ValueError("Inconsistent material inputs")
    seg = labels(read_rgb(path / (view + "-parts.png")))[::step, ::step]
    delta = np.abs(np.subtract(image, read_rgb(source / (view + "-background.png")), dtype=np.int16))
    visible = delta.max(2)[::step, ::step]
    delta = np.abs(np.subtract(actual, read_rgb(path / (view + "-background.png")), dtype=np.int16))
    solid = (visible > 9) & (delta.max(2)[::step, ::step] > 9)
    settings = linear(layer(probes / key, view, "material", grid))
    kind = np.rint(settings[:, :, 0] * 8 - 1).astype(int)
    buffers = [layer(probes / key, view, name, grid) for name in NAMES]
    valid = solid.copy()
    valid[[0, -1]] = False
    valid[:, [0, -1]] = False
    for role, (label, material, _) in SURFACES.items():
        match = solid & (seg == label) & (kind == material)
        y, x = np.nonzero(match & valid)
        if len(x) < 28:
            continue
        take = rng.choice(len(x), min(len(x), count), replace=False)
        xx = x[take, None] + np.tile(np.arange(-1, 2), 3)
        yy = y[take, None] + np.repeat(np.arange(-1, 2), 3)
        confidence = .49 + .51 * smooth(3, 31, visible[y[take], x[take]].astype("f"))
        confidence *= min(2.6, (len(x) / count)**.4)
        yield role, {"layers": np.stack([buf[yy, xx] for buf in buffers], 2), "valid": match[yy, xx],
                     "reference": image[yy * step, xx * step], "preview": actual[yy * step, xx * step],
                     "weight": confidence.astype("f")}


def collect(items, args, training):
    raw = read(args.report)
    if raw["layers"] != list(NAMES) or raw["step"] != 3:
        raise ValueError("Use material probes with three-pixel spacing")
    records = {s["hash"]: s for s in raw["cards"]}
    if len(records) != len(items) or set(records) != {s["hash"] for s in items}:
        raise ValueError("Incomplete material data")
    groups = {s: [] for s in SURFACES}
    for item in items:
        key = item["hash"]
        if fingerprint(item) not in training:
            continue
        if verify(item, args.probes, args.rendered, 3) != records[key]:
            raise ValueError(f"Probe validation changed for {key}")
        info = read(args.probes / f"{key}.json")
        diagnostic = read(args.diagnostics / f"{key}.json")
        if diagnostic["hash"] != key or diagnostic["referenceHashes"] != item["referenceHashes"]:
            raise ValueError(f"Diagnostics and dataset do not match for {key}")
        root = Path(item["reference"])
        rng = np.random.default_rng(args.seed ^ int(key[:8], 16))
        for view in VIEWS:
            for suffix in (".png", "-background.png"):
                name = view + suffix
                if digest(root / name) != item["referenceHashes"][name]:
                    raise ValueError(f"Reference changed for {key} {name}")
            for suffix in (".png", "-parts.png", "-background.png"):
                name = view + suffix
                if digest(args.rendered / key / name) != diagnostic["previewHashes"][name]:
                    raise ValueError(f"Preview changed for {key} {name}")
            for role, samples in neighborhood(info, key, view, args.probes, args.rendered, root, 3, args.limit, rng):
                groups[role].append(samples)
    return groups

def basis(layers, role):
    """All columns come from independent lighting, material settings and textures."""
    raw = {key: layers[:, i].astype("f") / 255. for i, key in enumerate(NAMES)}
    channels = {key: linear(layers[:, i]) for i, key in enumerate(NAMES)}
    w = np.array([.26, .65, .09], "f")
    rgb = raw["radiance"]
    bright = rgb @ w
    lum = channels["radiance"] @ w
    hue = (rgb - bright[:, None]) / (bright[:, None] + .094)
    dye = channels["pigment"].max(1)
    nx, ny, _ = ((channels["normal"] - .5) / .48).T
    altitude = (channels["reflection"][:, 1] - .5) / .48
    metal, gloss, extra = channels["optics"].T
    vis, occlusion, facing = channels["shadow"].T
    incident, shine, generic = channels["light"].T
    incident = np.maximum(0, incident * 2 - 1)
    shine = np.clip(shine * 2 - 1, 0., 1.)
    alpha, _, blend = channels["coverage"].T
    sheen = facing**10
    highlight = smooth(.23, .74, lum)
    mode = (np.rint(channels["material"][:, 1]*48 - 2) == 0).astype("f")
    slots = smooth(.45, .65, channels["material"][:, 2]*12 - 1)
    features = [
        ("1.", np.ones(len(nx), "f"), .18),
        ("dark", 1 - smooth(.008, .07, lum), .17),
        ("highlight", highlight, .2),
        ("stops", np.clip(np.log2(lum+.006) + 4, -3, 4), .08),
        ("hue.r", hue[:, 0], .21),
        ("hue.b", hue[:, 2], .21),
        ("chroma", smooth(.24, 1.5, np.ptp(rgb, axis=1) / (bright+.035)), .26),
        ("absorption", np.clip(np.log2(dye+.006) - np.log2(lum+.006), -3, 3), .13),
        ("dye", dye, .28),
        ("translucent", blend, .19),
        ("gap", 1-alpha, .23),
        ("m", metal, .21),
        ("g", gloss, .23),
        ("m * g", metal*gloss, .23),
        ("saturate(extraMetal)", extra, .18),
        ("standard", mode, .15),
        ("step(.5, surface.y)", slots, .17),
        ("incident", incident, .24),
        ("facing", facing, .23),
        ("n.y", ny, .17),
        ("n.x", nx, .12),
        ("(visibility - 1)", vis-1, .17),
        ("(occlusion - 1)", occlusion-1, .32),
        ("sheen", sheen, .24),
        ("glint", shine**8, .21),
        ("spark", shine**55, .24),
        ("altitude", altitude, .14),
        ("m * altitude", metal*altitude, .25),
        ("m * sheen", metal*sheen, .38),
        ("m * (1 - facing)", metal*(1-facing), .24),
        ("g * sheen", gloss*sheen, .28),
        ("g * spark", gloss*shine**55, .27),
        ("relief", facing-generic, .26),
        ("slope", np.clip(1 - abs(((channels["normal"]-.5)*(channels["geometric"]-.5)).sum(1)/.48**2), 0, 1), .25),
    ]
    if role == "hair":
        fallback, signal, filtered = channels["bundle"].T
        strength, variation, locks = channels["hair"].T
        spec = channels["specular"]
        features.extend([
            ("saturate(hairSpecular.w)", strength, .25),
            ("saturate(sampling.w)", locks, .28),
            ("dot(hairSpecular.rgb, weights)", spec @ w, .30),
            ("(hairSpecular.b - hairSpecular.r)", spec[:, 2] - spec[:, 0], .21),
            ("strandMap.y", variation*2-1, .22),
            ("strandMap.w", fallback, .22),
            ("density", filtered, .26),
            ("saturate(.1 * sampling.y)", signal, .2),
            ("density * highlight", filtered*highlight, .24),
        ])
    names, values, scales = zip(*features)
    return names, np.ascontiguousarray(np.column_stack(values), dtype="f"), np.asarray(scales, dtype="f")


def fit(role, batches, args):
    """Optimize RGB exposure and shape of local highlights, then prune redundant terms."""
    data = {name: np.concatenate([b[name] for b in batches]) for name in batches[0]}
    names, features, scales = basis(data["layers"].reshape(-1, len(NAMES), 3), role)
    a = data["reference"].astype("f") / 255.
    b = data["preview"].astype("f") / 255.
    radiance = data["layers"][:, :, NAMES.index("radiance")].astype("f") / 255.
    derivative = np.minimum(.29, (radiance + .055) * .294) * np.minimum(1., radiance / (b + .01))
    derivative *= data["valid"][:, :, None]
    weights = data["weight"] / data["weight"].sum()
    projection = np.array([[1, 1, 1], [.75, -.24, -.25], [-.18, -.145, .81]], "f")
    projection[1:] *= .38
    design = features * scales

    def objective(x):
        coef = x.reshape(len(names), 3).astype("f") @ projection
        pred = b + (design @ coef).reshape(b.shape) * derivative
        loss, grad = residual(a, pred, weights, args.mae, args.contrast)
        partial = (design.T @ (grad * derivative).reshape(-1, 3)) @ projection.T
        value = loss + .5 * args.penalty * (x @ x)
        return float(value) * 1000, 1000 * (partial.ravel().astype(float) + args.penalty * x)

    start = np.zeros(3 * len(names))
    answer = minimize(objective, start, jac=True, method="L-BFGS-B", bounds=[(-1.8, 1.8)] * len(start),
                      options={"ftol": 1.e-7, "maxiter": 30, "maxls": 15, "gtol": 1.e-5})
    if not np.isfinite(answer.x).all():
        raise ValueError("Non-finite material response")
    full = (answer.x.reshape(-1, 3) @ projection) * scales[:, None]
    values = features.astype(float)
    changes = values @ full
    tone = sparse_response(values, changes.mean(1, keepdims=True), args.terms)
    colour = sparse_response(values, changes - changes.mean(1, keepdims=True), min(args.terms, 6))
    coef = (tone + colour).round(5)
    before = residual(a, b, weights, args.mae, args.contrast)[0]
    predicted = b + (values @ coef).reshape(b.shape) * derivative
    after = residual(a, predicted, weights, args.mae, args.contrast)[0]
    return {"samples": len(b), "iterations": int(answer.nit), "termination": str(answer.message),
            "surrogateBefore": float(before), "surrogateAfter": float(after),
            "terms": {key: row.tolist() for key, row in zip(names, coef) if np.any(row)}}

# Local variables are scoped to the test shader. No paths or image contents enter the fit.
LIGHTING = """        float3 weights = float3(.26, .65, .09);
        float3 reflected = saturate(c);
        float3 display = 1.055 * pow(max(.00313, reflected), .416667) - .055;
        float brightness = dot(display, weights);
        float luma = dot(reflected, weights);
        float3 hue = (display - brightness) / (.094 + brightness);
        float spread = max(display.x, max(display.y, display.z)) - min(display.x, min(display.y, display.z));
        float chroma = smoothstep(.24, 1.5, spread / (.035 + brightness));
        float stops = clamp(log2(.006 + luma) + 4, -3, 4);
        float dark = 1 - smoothstep(.008, .07, luma);
        float highlight = smoothstep(.23, .74, luma);
        float dye = saturate(max(pigment.r, max(pigment.g, pigment.b)));
        float absorption = clamp(log2(.006 + dye) - log2(.006 + luma), -3, 3);
        float m = saturate(metal), g = saturate(gloss);
        float facing = saturate(abs(dot(n, v)));
        float sheen = pow(facing, 10);
        float incident = saturate(dot(n, l));
        float glint = pow(saturate(dot(n, h)), 8);
        float spark = pow(saturate(dot(n, h)), 55);
        float altitude = reflect(-v, n).y;
        float relief = facing - abs(dot(normalize(f.normal), v));
        float slope = saturate(1 - abs(dot(n, normalize(f.normal))));
        float translucent = settings.z < 0 ? 1 : 0;
        float standard = settings.w == 0 ? 1 : 0;
        float gap = 1 - saturate(tex.a);
        float density = filtered ? 1 : 0;"""


def experiment(source, results):
    """Compile the residual on top of the exact production shader, using distinct gain slots."""
    token = "    return float4(c, alpha);"
    if source.count(token) != 1 or not 1 <= len(results) <= len(SURFACES):
        raise ValueError("Invalid shader or empty material fit")
    body = ["    {", LIGHTING, "        float3 response = 0;"]
    parameters = []
    for i, (role, result) in enumerate(results.items()):
        slot = f"evaluation[{i // 4}].{'xyzw'[i % 4]}"
        parameters.append({"name": role, "slot": i, "range": [0, 1.35]})
        body.append(f"        if ({SURFACES[role][2]})\n        {{")
        for expr, rgb in result["terms"].items():
            value = ", ".join(f"{item:.5f}" for item in rgb)
            body.append(f"            response += float3({value}) * ({expr});")
        body.append(f"            response *= {slot};")
        body.append("        }")
    body.extend(["        c *= exp2(clamp(response, -1.14, 1.06));", "    }", token])
    prefix = "cbuffer MaterialStudy : register(b2) { float4 evaluation[32]; };\n"
    return prefix + source.replace(token, "\n".join(body)), parameters


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for argument in ("dataset", "rendered", "diagnostics", "probes", "report", "output"):
        parser.add_argument(argument, type=Path)
    parser.add_argument("--seed", type=int, default=441)
    parser.add_argument("--source", type=Path, default=SOURCE)
    parser.add_argument("--limit", type=int, default=140, help="maximum samples per view and surface")
    parser.add_argument("--terms", type=int, default=19)
    parser.add_argument("--contrast", type=float, default=.63)
    parser.add_argument("--mae", type=float, default=1.05)
    parser.add_argument("--penalty", type=float, default=.00038)
    args = parser.parse_args()
    if not (8 <= args.limit <= 2000 and 1 <= args.terms <= 34 and 0 < args.penalty <= 1
            and 0 <= args.contrast <= 10 and 0 <= args.mae <= 10):
        raise ValueError("Invalid material fit options")
    args.output.mkdir(exist_ok=False, parents=True)
    items = cases(args.dataset)
    groups = [fingerprint(item) for item in items]
    held = reserved_families(groups, args.seed)
    if len(set(groups)) < 2 or not held:
        raise ValueError("Need independent training and holdout families")
    batches = collect(items, args, set(groups) - held)
    proposed = {}
    for role, chunks in batches.items():
        if not chunks:
            continue
        record = fit(role, chunks, args)
        print(role, record["samples"], record["surrogateBefore"], record["surrogateAfter"], flush=True)
        if record["terms"] and record["surrogateAfter"] < record["surrogateBefore"]:
            proposed[role] = record
    held_cards = sorted(item["hash"] for item, family in zip(items, groups) if family in held)
    write(args.output / "fit.json", {"seed": args.seed, "holdout": held_cards, "proposals": proposed,
                                     "sourceSha256": digest(args.source), "probeReportSha256": digest(args.report)})
    if not proposed:
        print("No material response improved the local objective")
        return
    program, parameters = experiment(args.source.read_text("utf-8-sig"), proposed)
    (args.output / "probe.hlsl").write_text(program, encoding="utf-8")
    write(args.output / "probe.json", {
        "seed": args.seed, "fitSeed": args.seed, "fitHoldout": held_cards,
        "parameters": parameters, "source": "probe.hlsl", "entries": ["PS"], "neutral": [],
        "parts": list(proposed),
        "screen": {"cards": 6, "candidates": 40, "keep": 12, "divide": 2},
        "adaptive": {"method": "bayes", "rounds": 2, "size": 8},
        "validate": {"cards": 14, "keep": 2},
    })


if __name__ == "__main__":
    main()
