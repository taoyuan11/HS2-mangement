"""Search shared independent rendering parameters. Cached game pixels are scorer inputs only."""

import argparse
import json
import math
import subprocess
import time
from pathlib import Path

import numpy as np
from scipy.linalg import cho_factor, cho_solve
from scipy.optimize import minimize
from scipy.special import ndtr
from scipy.stats import qmc

from maker_dataset import IMAGES, VIEWS, cases, digest, maker, read, write

METRICS = ("ssim", "mae", "iou", "solidIou", "coreSsim", "coreMae", "anchorSsim", "anchorMae")
DETAIL = ("referenceContrast", "previewContrast", "contrastMae")
CHANNELS = ("x", "y", "z", "rx", "ry", "rz", "sx", "sy", "sz")
BASE = {"useShader": False}


def fingerprint(item):
    """Keep cards sharing exactly the same set of companion mods on the same side of the holdout."""
    manifest = Path(item["reference"]) / "package.json"
    if digest(manifest) != item["verified"]["manifestSha256"]:
        raise ValueError(f"Modified reference manifest: {manifest}")
    return tuple(sorted(m["sha256"].upper() for m in read(manifest)["mods"]))


def reserved_families(families, seed):
    """One common validation split for all fitted parts and every search stage."""
    groups = sorted(set(families))
    if len(groups) < 4:
        raise ValueError("Need at least four distinct companion packages")
    np.random.default_rng(seed).shuffle(groups)
    return set(groups[::4])


def sample_order(items, records, families, parts=()):
    """Choose medoids covering full/portrait, missing mods and distinct patterns of error."""
    names = ("head", "eyes", "body", "hair", "clothes", "accessory", "gap", "background")
    data, weights = [], []
    for item in items:
        record = records[item["hash"]]
        rows = list(record["views"].values())
        loss = {k: np.mean([r["parts"].get(k, {}).get("loss", 0) for r in rows]) for k in names}
        if parts and sum(loss[k] for k in parts) == 0:
            continue
        values = [loss[k] for k in names] + [r["highContrast"]["iou"] for r in rows]
        values.extend([float(item["portrait"]), float(bool(record["missing"] or record["unmatched"]))])
        data.append((item, values))
        weights.append(sum(loss[k] for k in parts) if parts else 1)
    if not data:
        raise ValueError("No examples contain the requested parts")
    x = np.array([row for _, row in data])
    x = np.clip((x - x.mean(axis=0)) / np.maximum(0.01, x.std(axis=0)), -2.8, 2.8)
    x[:, -2:] *= [2.3, 1.3]
    distance = np.linalg.norm(x[:, None, :] - x[None, :, :], axis=-1)
    importance = np.sqrt(np.array(weights) / np.mean(weights))
    remaining = np.ones(len(data), dtype=bool)
    result, best = [], distance.max(axis=1) + 1
    while remaining.any():
        gain = np.maximum(0, best[:, None] - distance).T @ importance
        index = np.argmax(np.where(remaining, gain, -1))
        item = data[index][0]
        result.append(item)
        best = np.minimum(best, distance[index])
        remaining &= [families[item["hash"]] != families[c["hash"]] for c, _ in data]
    return result


class Space:
    def __init__(self, parameters):
        self.params = parameters
        self.low, self.high = np.asarray([p["range"] for p in parameters], dtype=float).T
        if not np.all(np.isfinite([self.low, self.high])) or np.any(self.high <= self.low):
            raise ValueError("Invalid parameter bounds")
        targets = set()
        for p in parameters:
            if sum(k in p for k in ("slot", "bone", "light")) != 1:
                raise ValueError("Expected one of slot, bone or light")
            if "slot" in p and (type(p["slot"]) is not int or not 0 <= p["slot"] < 128):
                raise ValueError("Shader slot must be in 0..127")
            if "bone" in p and (not p["bone"] or p["channel"] not in CHANNELS):
                raise ValueError("Invalid bone or channel")
            targets.add((p.get("slot"), p.get("bone"), p.get("channel") if "bone" in p else None))
        if len(targets) != len(parameters) or len(set(p["name"] for p in parameters)) != len(parameters):
            raise ValueError("Duplicate parameters")

    def encode(self, point):
        x = np.asarray(point, dtype=float)
        if x.shape != self.low.shape or not np.all((0 <= x) & (x <= 1)):
            raise ValueError("Candidate outside search space")
        variant, values = {}, {}
        for p, v in zip(self.params, self.low + (self.high - self.low) * x):
            value = values[p["name"]] = float(v)
            if "slot" in p:
                slots = variant.setdefault("parameters", [])
                slots.extend([0.] * (p["slot"] + 1 - len(slots)))
                slots[p["slot"]] = value
            elif "bone" in p:
                bone = variant.setdefault("bones", {}).setdefault(p["bone"], [0.] * 9)
                bone[CHANNELS.index(p["channel"])] = value
            else:
                variant["light"] = value
        return {"variant": variant, "values": values, "point": x.tolist()}


def generate(space, count, seed):
    if count < 2:
        raise ValueError("At least two initial candidates are needed")
    design = qmc.LatinHypercube(d=len(space.params), seed=seed).random(count - 1)
    return [space.encode(x) for x in np.vstack((np.full_like(space.low, 0.5), design))]


def propose(points, scores, count, seed, method):
    """Fit a regularized local quadratic or optimize batch GP expected improvement."""
    x = np.asarray(points)
    n, d = x.shape
    if count < 1 or n < 2 or not np.isfinite(scores).all():
        raise ValueError("Invalid adaptive search data")
    y = (scores - np.mean(scores)) / max(1e-10, np.std(scores))
    best = x[np.argmax(y)]
    rng = np.random.default_rng(seed)
    if method == "least-squares":
        def features(p):
            u = p - best
            return np.concatenate((u, u ** 2, np.ones_like(u[..., :1])), axis=-1)
        a = features(x)
        weights = np.exp(-np.sum((x - best)**2, axis=1) / d)
        coeff = np.linalg.lstsq(np.vstack([a * weights[:, None], 0.06 * np.eye(a.shape[1])]),
                                np.r_[y * weights, np.zeros(a.shape[1])], rcond=None)[0]
        optimum = minimize(lambda point: -features(point) @ coeff, best, bounds=[(0, 1)] * d).x
        result = np.linspace(best, optimum, count + 1)[1:]
        result[:-1] += rng.normal(0, 0.038, result[:-1].shape)
        return result.clip(0, 1)
    if method != "bayes":
        raise ValueError(f"Unknown search method {method}")

    def kernel(a, b):
        distance = np.maximum(0, (a*a).sum(1)[:, None] + (b*b).sum(1) - 2 * a @ b.T)
        return np.exp(-distance / (0.22 * d))

    model = cho_factor(kernel(x, x) + np.eye(n) * 1e-4)
    pool = np.vstack([qmc.Sobol(d, seed=seed).random_base2(11),
                      (best + rng.normal(0, 0.12, (1024, d))).clip(0, 1)])
    cov = kernel(pool, x)
    mean = cov @ cho_solve(model, y)
    sigma = np.sqrt(np.maximum(1e-12, 1 - (cov * cho_solve(model, cov.T).T).sum(axis=1)))
    z = (mean - max(y) - 0.01) / sigma
    improvement = sigma * (z * ndtr(z) + np.exp(-0.5*z*z) / math.sqrt(2*math.pi))
    selected = []
    for _ in range(count):
        idx = improvement.argmax()
        selected.append(pool[idx])
        # Avoid filling a batch with near-duplicates of a single maximum.
        improvement *= 1 - kernel(pool, pool[idx:idx+1]).ravel() ** 12
        improvement[idx] = -np.inf
    return np.asarray(selected)


def measurements(rows, count, *, require_detail=False):
    """Read a complete run. Historical replays may lack contrast data, new trials must include it."""
    data = []
    widths = set()
    for row in rows:
        if len(row) != count:
            raise ValueError("Incomplete trial result")
        line = []
        for v in row:
            values = [v["ssim"], v["mae"], v["iou"], v["solidIou"], v["core"]["ssim"], v["core"]["mae"],
                      v["anchor"]["ssim"], v["anchor"]["mae"]]
            if "contrast" in v["anchor"]:
                c = v["anchor"]["contrast"]
                values.extend([c["reference"], c["preview"], c["mae"]])
            widths.add(len(values))
            line.append(values)
        data.append(line)
    if len(widths) != 1 or (require_detail and widths != {len(METRICS + DETAIL)}):
        raise ValueError("Inconsistent or absent contrast measurements")
    data = np.asarray(data, dtype=float)
    if not data.size or not np.isfinite(data).all():
        raise ValueError("Empty or non-finite trial result")
    if data.shape[2] > 8 and (np.any(data[..., 8:] < 0) or np.any(abs(data[..., 8] - data[:, :1, 8]) > 1.e-9)):
        raise ValueError("Invalid contrast readings or different fixed reference masks")
    return data


def rank(data):
    """All objectives are paired differences against the original shader and pose at the same resolution."""
    if data.ndim != 3 or data.shape[2] not in (len(METRICS), len(METRICS + DETAIL)):
        raise ValueError("Unexpected calibration columns")
    delta = data[:, 1:] - data[:, :1]
    # Both fixed masks come from the reference. Spreading or fading a glow cannot dilute their errors.
    utility = delta[..., :8] @ [1.0, -0.0024, 0.032, 0.032, 0.135, -0.00061, 0.45, -0.0012]
    if data.shape[2] == len(METRICS + DETAIL):
        distance = abs(data[..., 9] - data[..., 8])
        utility -= .007 * (distance[:, 1:] - distance[:, :1]) + .002 * delta[..., 10]
    # Downweight solutions that gain on one example at the expense of the rest.
    return utility.mean(axis=0) - 0.10 * np.minimum(0, utility).std(axis=0)


def family_stability(diff, groups):
    """Ensure one unusually good costume cannot hide regressions on the remaining families."""
    group_ids, inv, counts = np.unique(groups, return_inverse=True, return_counts=True)
    if len(group_ids) < 2 or len(inv) != len(diff):
        raise ValueError("Family stability requires more than one family")
    total = np.zeros((len(group_ids), diff.shape[1]))
    np.add.at(total, inv, diff)
    remaining = (diff.sum(axis=0) - total) / (len(diff) - counts[:, None])
    return {"families": len(counts), "wins": int((total[:, 0] > 0).sum()),
            "worstLeaveOneOutSsimGain": float(remaining[:, 0].min()),
            "worstLeaveOneOutMaeChange": float(remaining[:, 1].max())}


def regression(data, holdout, groups=None):
    """Only accept global and unseen-family improvements. Do not confuse promotion with absolute parity."""
    holdout = np.asarray(holdout, dtype=bool)
    if holdout.shape != (len(data),) or not holdout.any() or holdout.all() or data.shape[1] < 2:
        raise ValueError("Regression requires both candidates and unseen card families")
    if groups is not None:
        groups = np.asarray(groups)
        if groups.shape != holdout.shape or np.intersect1d(groups[holdout], groups[~holdout]).size:
            raise ValueError("Split families cross the holdout boundary")
    scores = rank(data)
    names = METRICS + DETAIL if data.shape[2] == len(METRICS + DETAIL) else METRICS
    reports = []
    for col in range(1, data.shape[1]):
        diff = data[:, col] - data[:, 0]
        avg = diff.mean(axis=0)
        test = diff[holdout].mean(axis=0)
        valid = (scores[col - 1] > 0 and min(avg[0], test[0]) > 0 and max(avg[1], test[1]) < 0
                 and min(avg[2], avg[3]) >= -0.001 and avg[4] >= -0.0005 and diff[:, 0].min() >= -0.03
                 and avg[6] >= 0 and avg[7] <= 0)
        stability = family_stability(diff, groups) if groups is not None else {}
        if stability:
            valid = (valid and stability["worstLeaveOneOutSsimGain"] >= -1e-10
                     and stability["worstLeaveOneOutMaeChange"] <= 1e-8)
        detail = {}
        if len(names) > len(METRICS):
            # A soft lens can raise SSIM by erasing unresolved strands. On the same fixed masks
            # guard the contrast range as well as the per-pixel discrepancy (which penalises noise).
            gap = abs(data[:, col, 9] - data[:, col, 8]) - abs(data[:, 0, 9] - data[:, 0, 8])
            detail = {"contrastGapChange": float(gap.mean()), "holdoutContrastGapChange": float(gap[holdout].mean())}
            valid = valid and gap.mean() <= .01 and gap[holdout].mean() <= .025 and avg[10] <= .025
        reports.append({"eligible": bool(valid), "stability": stability, "delta": dict(zip(names, avg)),
                        "holdoutDelta": dict(zip(names, test)), **detail, "worst": float(diff[:, 0].min()),
                        "wins": int((diff[:, 0] > 0).sum()), "score": scores[col - 1]})
    chosen = max((i for i, r in enumerate(reports, 1) if r["eligible"]), key=lambda i: scores[i-1], default=0)
    rows = data[:, chosen]
    passed = (rows[:, 0] >= 0.99) & (rows[:, 1] <= 2)
    return {"selected": chosen, "reports": reports, "views": len(data), "holdoutViews": int(holdout.sum()),
            "passed": int(passed.sum()), "numericPass": bool(passed.all()),
            "baseline": dict(zip(names, data[:, 0].mean(axis=0))), "effective": dict(zip(names, rows.mean(axis=0)))}


def validate_identity(data, tolerance=1.e-10):
    """An optional neutral setting must reproduce the built-in baseline before ranking any candidates."""
    if data.ndim != 3 or data.shape[1] < 3 or data.shape[2] not in (len(METRICS), len(METRICS + DETAIL)):
        raise ValueError("Neutral probe requires baseline, neutral and at least one candidate")
    drift = abs(data[:, 1] - data[:, 0])
    if not np.all(drift <= tolerance):
        row, column = np.unravel_index(np.argmax(drift), drift.shape)
        raise ValueError(f"Neutral shader changed {(METRICS + DETAIL)[column]} at view {row}: {drift[row, column]:.9g}")
    return np.delete(data, 1, axis=1)


def resources(tool):
    """Hashes of the independent resources that the trial executable reads beside itself."""
    root = tool.resolve(strict=True).parent
    files = [root / "classdata.tpk", root / "native" / "win-x64" / "7z.dll"]
    files.extend(sorted((root / "Resources" / "Standalone").glob("*")))
    return {f.relative_to(root).as_posix(): digest(f) for f in files if f.is_file()}


def reuse_stage(previous, label, plan, output, items):
    """Copy only verified raw measurements. Recompute rankings and decisions with the current code."""
    if previous is None or label == "regression":
        return False
    report = previous / (label + "-scores.json")
    if not report.is_file():
        return False
    saved = read(report)
    old_plan = previous / plan.name
    if digest(old_plan) != saved.get("planSha256") or read(old_plan) != read(plan):
        raise ValueError(f"Different trial plan for {label}")
    files = []
    for item in items:
        key = item["hash"]
        result = previous / label / (key + ".json")
        if digest(result) != saved.get("resultHashes", {}).get(key):
            raise ValueError(f"Modified trial result for {label} {key}")
        files.append(result)
    output.mkdir(exist_ok=False)
    for path in files:
        write(output / path.name, read(path))
    return True


def trial(tool, library, root, label, items, candidates, shader, views=VIEWS, divide=1, roi=None, cache=None,
          neutral=None, previous=None):
    if not candidates or not items or not views or len(set(views)) != len(views) or not set(views) <= set(VIEWS):
        raise ValueError("Invalid trial stage or views")
    controls = [BASE]
    if neutral is not None:
        if ("source" not in shader or not isinstance(neutral, list) or len(neutral) > 128 or
                any(type(x) not in (int, float) or not math.isfinite(x) for x in neutral)):
            raise ValueError("Expected a finite neutral vector and a calibration shader")
        controls.append({"parameters": neutral})
    config = dict(shader, cases=[{k: i[k] for k in ("card", "hash", "reference")} for i in items],
                  variants=[*controls, *[x["variant"] for x in candidates]], views=views, divide=divide)
    if roi is not None:
        config["roi"] = roi
    if cache:
        config["cache"] = str(cache.resolve())
    plan, output = root / (label + ".json"), root / label
    write(plan, config)
    start = time.monotonic()
    reused = reuse_stage(previous, label, plan, output, items)
    if not reused:
        subprocess.run([str(tool), str(library), str(plan), str(output)], check=True)
    rows, load, hits = [], 0, 0
    for item in items:
        result = read(output / (item["hash"] + ".json"))
        if (result["hash"] != item["hash"] or result["mods"] != item["verified"]["verifiedMods"]
                or result["divide"] != divide or set(result["views"]) != set(views)):
            raise ValueError("Inconsistent cards, cameras, resolution or mods")
        load += result["loadSeconds"]
        hits += int(result.get("cacheHit", False))
        rows.extend(result["views"][v] for v in views)
    data = measurements(rows, len(config["variants"]), require_detail=True)
    if neutral is not None:
        data = validate_identity(data)
    scores = rank(data)
    order = np.argsort(-scores, kind="stable")
    seconds = time.monotonic() - start
    write(root / (label + "-scores.json"), {
        "seconds": seconds, "loadSeconds": 0 if reused else load, "cacheHits": 0 if reused else hits,
        "reused": reused, "cases": len(items), "planSha256": digest(plan),
        "resultHashes": {i["hash"]: digest(output / (i["hash"] + ".json")) for i in items},
        "renderedFrames": 0 if reused else len(rows) * len(config["variants"]),
        "frames": len(rows) * len(config["variants"]), "neutralChecked": neutral is not None,
        "candidates": [{**candidates[i], "index": int(i + 1), "variantIndex": int(i + len(controls)),
                        "score": float(scores[i]),
                        "delta": dict(zip(METRICS + DETAIL, (data[:, i + 1] - data[:, 0]).mean(axis=0)))}
                       for i in order]})
    status = "reused" if reused else "rendered"
    print(f"{label} {status} {len(candidates)} candidates on {len(items)} cards, {seconds:.2f}s, best {scores.max():+.6f}",
          flush=True)
    return data, scores


def distinct(candidates, scores, keep):
    if keep < 1:
        raise ValueError("Expected a positive finalist count")
    result, keys = [], set()
    for i in np.argsort(-np.asarray(scores), kind="stable"):
        candidate = candidates[i]
        key = json.dumps(candidate["variant"], sort_keys=True)
        if key not in keys:
            keys.add(key)
            result.append(candidate)
            if len(result) == keep:
                break
    return result


def sweep(args):
    items = cases(args.dataset)
    spec = read(args.spec)
    space = Space(spec["parameters"])
    seed = int(spec.get("seed", 371))
    records = {i["hash"]: read(args.diagnostics / (i["hash"] + ".json")) for i in items}
    families = {i["hash"]: fingerprint(i) for i in items}
    for item in items:
        rec = records[item["hash"]]
        if rec["hash"] != item["hash"] or rec["referenceHashes"] != item["referenceHashes"]:
            raise ValueError("Diagnostics and dataset differ")
        for name in ("fixture.json", *IMAGES):
            if digest(Path(item["reference"]) / name) != item["referenceHashes"][name]:
                raise ValueError(f"Modified reference: {name}")
    # When parameters came from a surface fit, preserve the very same package split.
    # Even cards used only in the fitted basis must be excluded from the test group.
    reserved = set()
    if "fitSeed" in spec:
        reserved = reserved_families(families.values(), int(spec["fitSeed"]))
        if sorted(item["hash"] for item in items if families[item["hash"]] in reserved) != spec["fitHoldout"]:
            raise ValueError("Fitting and search validation groups differ")
    eligible = [item for item in items if families[item["hash"]] not in reserved]
    order = sample_order(eligible, records, families, spec.get("parts", ()))
    screen, check = spec.get("screen", {}), spec.get("validate", {})
    n, m = int(screen.get("cards", 6)), int(check.get("cards", 14))
    if n < 1 or m < 1 or n + m > len(order) or (not reserved and n + m == len(order)):
        raise ValueError("Leave at least one independent family for the regression test")
    initial, validation = order[:n], order[n:n + m]
    used = {families[i["hash"]] for i in order[:n + m]}
    unseen = reserved or (set(families.values()) - used)
    holdout = [families[i["hash"]] in unseen for i in items]
    shader = {}
    if "source" in spec:
        shader["source"] = str((args.spec.parent / spec["source"]).resolve(strict=True))
        shader["entries"] = spec["entries"]
        if "slotBounds" in spec:
            if not isinstance(spec["slotBounds"], bool):
                raise ValueError("slotBounds must be a boolean")
            shader["slotBounds"] = spec["slotBounds"]
    elif any("slot" in p for p in space.params):
        raise ValueError("Shader slots require a calibration shader")
    manifest = {
        "spec": spec, "toolSha256": digest(args.tool),
        "datasetSha256": digest(args.dataset), "independentResources": resources(args.tool),
        "library": str(args.library.resolve()),
        "sourceSha256": digest(Path(shader["source"])) if shader else None,
        "screen": [i["hash"] for i in initial], "validate": [i["hash"] for i in validation],
        "holdout": [i["hash"] for i, unseen in zip(items, holdout) if unseen],
    }
    previous = getattr(args, "resume_from", None)
    if previous is not None:
        if read(previous / "search.json") != manifest:
            raise ValueError("Cannot resume with changed data, experiment, renderer or independent resources")
        # The same card count and mod count alone do not establish that packages are unchanged.
        earlier = set(manifest["screen"] + manifest["validate"])
        for item in items:
            if item["hash"] in earlier:
                verified = maker["check_package"](Path(item["reference"]), Path(item["package"]), item["hash"])
                if verified != item["verified"]:
                    raise ValueError("Companion mods changed since the recorded experiment")
    args.output.mkdir(parents=True, exist_ok=False)
    write(args.output / "search.json", manifest)

    def run(label, dataset, options, stage):
        return trial(args.tool, args.library, args.output, label, dataset, options, shader,
                     stage.get("views", VIEWS), stage.get("divide", 1), stage.get("roi"),
                     None if label == "regression" else args.cache, neutral=spec.get("neutral"), previous=previous)

    candidates = generate(space, int(screen.get("candidates", 64)), seed)
    _, scores = run("screen", initial, candidates, screen)
    adapt = spec.get("adaptive", {})
    method, count = adapt.get("method", "bayes"), int(adapt.get("size", 12))
    strategy = None
    for step in range(int(adapt.get("rounds", 0))):
        if method == "cma":
            if strategy is None:
                import cma
                center = candidates[np.argmax(scores)]["point"]
                strategy = cma.CMAEvolutionStrategy(center, 0.16, {
                    "seed": seed or 1, "popsize": count, "bounds": [0., 1.], "verbose": -9, "verb_log": 0})
            points = strategy.ask()
        else:
            points = propose([x["point"] for x in candidates], scores, count, seed + 1 + step, method)
        extra = [space.encode(point) for point in points]
        _, values = run(f"search-{step:02}", initial, extra, screen)
        if strategy is not None:
            strategy.tell(points, -values)
        candidates.extend(extra)
        scores = np.r_[scores, values]
    shortlist = distinct(candidates, scores, int(screen.get("keep", 12)))
    if args.through == "screen":
        return
    _, valid_scores = run("validate", validation, shortlist, check)
    finalists = distinct(shortlist, valid_scores, int(check.get("keep", 2)))
    if args.through == "validate":
        return
    # Never carry a crop, reduced resolution or camera subset into a final evaluation.
    data, _ = run("regression", items, finalists, {})
    family_ids = {k: i for i, k in enumerate(sorted(set(families.values())))}
    groups = [family_ids[families[item["hash"]]] for item in items]
    result = regression(data, np.repeat(holdout, len(VIEWS)), np.repeat(groups, len(VIEWS)))
    chosen = result["selected"]
    result["profile"] = finalists[chosen - 1] if chosen else {"variant": BASE}
    write(args.output / "decision.json", result)
    print(f"Selected {chosen}, {result['passed']} of {result['views']} pass absolute parity")
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dataset", type=Path)
    parser.add_argument("diagnostics", type=Path)
    parser.add_argument("spec", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--tool", type=Path, required=True)
    parser.add_argument("--library", type=Path, required=True)
    parser.add_argument("--cache", type=Path, help="Optional private scene cache for screening and validation only")
    parser.add_argument("--resume-from", type=Path,
                        help="Reuse completed screening and validation stages from a trusted prior output")
    parser.add_argument("--through", choices=["screen", "validate", "regression"], default="regression")
    result = sweep(parser.parse_args())
    if result is not None:
        raise SystemExit(0 if result["numericPass"] else 1)
