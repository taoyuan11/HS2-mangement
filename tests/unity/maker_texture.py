"""Measure texture detail and alignment on the shared opaque interior of each independent mesh.

This test is supplementary. The regular SSIM and channel-error gates always use the foreground
union, including missing parts, edges, transparent surfaces and mixed pixels.
"""
import argparse
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import cv2
import numpy as np
from PIL import Image

from maker_dataset import VIEWS, cases, digest, read, write
from maker_diagnostics import PARTS, labels
from maker_motion import load_surface


def read_image(path, hashes, size):
    if digest(path) != hashes[path.name]:
        raise ValueError(f"Changed image: {path}")
    with Image.open(path) as image:
        if list(image.size) != size:
            raise ValueError(f"Wrong image size: {path}")
        return np.asarray(image.convert("RGB"))


def detail(image, y, x):
    """A difference-of-Gaussians pyramid evaluated at the original submesh samples."""
    gray = cv2.cvtColor(image, cv2.COLOR_RGB2GRAY).astype("f")
    bands = [gray[y, x]]
    # Blur the full image for narrow kernels. The two wider kernels use an area-filtered level.
    w, h = gray.shape[::-1]
    small = cv2.resize(gray, (max(1, w // 4), max(1, h // 4)), interpolation=cv2.INTER_AREA)
    for sigma in (.87, 2.95, 7.2, 21.):
        if sigma <= 3:
            radius = round(2 * sigma)
            low = cv2.GaussianBlur(gray, (2 * radius + 1, 2 * radius + 1), sigma)
        else:
            low = cv2.GaussianBlur(small, (0, 0), sigma * .25)
            low = cv2.resize(low, (w, h), interpolation=cv2.INTER_CUBIC)
        bands.append(low[y, x])
    return np.column_stack([bands[0], *(a - b for a, b in zip(bands, bands[1:]))])


def metrics(a, b):
    if a.shape != b.shape or a.ndim != 2 or a.shape[1] != 5 or not len(a):
        raise ValueError("Expected aligned samples of luminance and four frequency bands")
    if not np.isfinite(a).all() or not np.isfinite(b).all():
        raise ValueError("Invalid luminance sample")
    def row(t):
        return [t[:, 0].mean(), t[:, 0].std(), *np.abs(t[:, 1:]).mean(axis=0)]
    u, v = a[:, 1:], b[:, 1:]
    energy = np.sqrt(np.sum(u * u, axis=0) * np.sum(v * v, axis=0))
    corr = np.sum(u * v, axis=0) / np.maximum(energy, 1.e-6)
    return {"points": len(a), "reference": np.asarray(row(a), float).tolist(),
            "preview": np.asarray(row(b), float).tolist(), "correlation": corr.astype(float).tolist()}


def interior(a, a_bg, b, b_bg, regions):
    # A dark part against a similarly dark background offers little evidence about detail.
    def visible(rgb, background):
        return cv2.absdiff(rgb, background).max(axis=2) > 15
    kernel = np.ones((7, 7), "u1")
    single = cv2.erode(regions, kernel) == cv2.dilate(regions, kernel)
    return single & (regions > 0) & (regions < 8) & visible(a, a_bg) & visible(b, b_bg)


def aggregate(records):
    if not records:
        return {"points": 0}
    # A whole-screen close-up and a full-body test should both affect the result.
    weights = [min(5000, r["points"]) for r in records]

    def average(key):
        return np.average([r[key] for r in records], weights=weights, axis=0)

    ref, actual = average("reference"), average("preview")
    corr = average("correlation")
    hints = []
    if corr[3] < .45:
        hints.append("pose, binding or occlusion")
    if ref[1] > 5 and actual[1] < ref[1] * .76:
        hints.append("compressed luminance range")
    if ref[3] > 1 and actual[3] < ref[3] * .75:
        hints.append("texture filtering or missing layers")
    if abs(actual[0] - ref[0]) > 5.:
        hints.append("exposure or pigment")
    return {"points": sum(r["points"] for r in records), "observations": len(records),
            "reference": ref.tolist(), "preview": actual.tolist(), "correlation": corr.tolist(), "hints": hints}


def measure(item, rendered, diagnostics, trials):
    key = item["hash"]
    preview, reference = rendered / key, Path(item["reference"])
    evaluated, sample = read(diagnostics / (key + ".json")), read(trials / (key + ".json"))
    if (sample["hash"] != key or evaluated["hash"] != key or sample["divide"] != 1 or
            evaluated["referenceHashes"] != item["referenceHashes"] or evaluated["cameraError"] > .0001 or
            digest(reference / "fixture.json") != item["referenceHashes"]["fixture.json"]):
        raise ValueError("Need full-resolution renders and their matching diagnostics and surface samples")
    size = item["size"]
    result = {}
    for camera in read(reference / "fixture.json")["Views"]:
        view = camera["Name"]
        if view not in VIEWS or digest(trials / key / "0" / (view + ".png")) != evaluated["previewHashes"][view + ".png"]:
            raise ValueError(f"Preview and sample differ: {key} {view}")
        meta = sample["surfaces"][view]
        rows, _, _, _ = load_surface(trials / key, view, meta, camera, size)
        a, a_bg, b, b_bg = [read_image(path / (view + suffix), manifest, size)
                             for path, manifest in [(reference, item["referenceHashes"]), (preview, evaluated["previewHashes"])]
                             for suffix in (".png", "-background.png")]
        part = labels(read_image(preview / (view + "-parts.png"), evaluated["previewHashes"], size))
        keep = interior(a, a_bg, b, b_bg, part)
        x, y, tag, mesh = rows[:, :4].astype(int).T
        result[view] = []
        selected = keep[y, x] & (part[y, x] == tag)
        x, y, tag, mesh = (t[selected] for t in (x, y, tag, mesh))
        if not len(x):
            continue
        if mesh.min() < 0 or mesh.max() >= len(meta["meshes"]):
            raise ValueError("Invalid submesh")
        u, v = detail(a, y, x), detail(b, y, x)
        for index in np.unique(mesh):
            section = mesh == index
            if section.sum() < 60:
                continue
            piece = meta["meshes"][index]
            codes = np.unique(tag[section])
            if len(codes) != 1:
                raise ValueError("Ambiguous surface label")
            result[view].append({"mesh": int(index), "role": piece["role"], "slot": piece["slot"],
                                 "part": PARTS[int(codes[0])], **metrics(u[section], v[section])})
    if set(result) != set(VIEWS):
        raise ValueError("Missing texture views")
    return key, result


def run(items, rendered, diagnostics, trials, output, jobs):
    if not 1 <= jobs <= 12:
        raise ValueError("Use between 1 and 12 workers")
    cv2.setNumThreads(1)
    output.mkdir(parents=True, exist_ok=False)
    groups = defaultdict(list)

    def one(item):
        return measure(item, rendered, diagnostics, trials)

    with ThreadPoolExecutor(jobs) as pool:
        for index, (key, views) in enumerate(pool.map(one, items), 1):
            for view, rows in views.items():
                for row in rows:
                    part = row["part"]
                    for category in (part, f"{part}/{view}", f"{part}/role={row['role']}"):
                        groups[category].append(row)
            write(output / (key + ".json"), {"hash": key, "views": views})
            print(f"{index}/{len(items)}  {key}", flush=True)
    write(output / "summary.json", {"columns": ["mean", "deviation", "fine", "small", "medium", "large"],
          "correlationColumns": ["fine", "small", "medium", "large"],
          "groups": {k: aggregate(rows) for k, rows in sorted(groups.items())}})


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("dataset", "rendered", "diagnostics", "trials", "output"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--jobs", type=int, default=2)
    args = parser.parse_args()
    run(cases(args.dataset), args.rendered, args.diagnostics, args.trials, args.output, args.jobs)
