"""Export sparse diagnostic layers from the independent shader, separate from parity scoring.

The renderer reads only the fixture and independent scene in this mode. Before interpreting
diagnostic values, compare the baseline layer byte-for-byte against the official PNG grid.
Blended, occluded and anti-aliased samples report the composite of the visible surfaces.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np
from PIL import Image

from maker_dataset import VIEWS, cases, digest, read, write

SOURCE = Path(__file__).resolve().parents[2] / "src/HS2Manager.NativeRendering/Shaders/Independent.hlsl"
LAYERS = {
    "radiance": "c",
    "pigment": "pigment",
    "material": "float3((settings.y+1)/8.,(settings.w+2)/48.,(surface.y+1)/12.)",
    "unlit": "tex.rgb",
    "normal": "n*.48+.5",
    "geometric": "normalize(f.normal)*.48+.5",
    "reflection": "reflect(-v,n)*.48+.5",
    "optics": "float3(metal,gloss,extraMetal)",
    "shadow": "float3(visibility,occlusion,abs(dot(n,v)))",
    "light": "float3(dot(n,l)*.5+.5,dot(n,h)*.5+.5,abs(dot(normalize(f.normal),v)))",
    "coverage": "float3(tex.a,alpha,settings.z<0 ? 1 : 0)",
    "finish": "zone.rgb",
    "channels": "float3(map.r,map.g,map.a)",
    "relief": "normalImage.SampleBias(texSampler,f.uv,.4).rga",
    "bundle": "float3(strandMap.w,saturate(sampling.y*.1),filtered?1:0)",
    "hair": "float3(hairSpecular.w,saturate(strandMap.y*.5+.5),saturate(sampling.w))",
    "specular": "hairSpecular.rgb",
    "weave": "weave.xyz",
}
NAMES = ("baseline", *LAYERS)


def shader(source):
    """Make diagnostics by replacing the output of the trusted standalone shader."""
    branch = "\n".join(f"    if (mode == {i}) return float4(saturate({expr}), alpha);"
                       for i, expr in enumerate(LAYERS.values(), 1))
    header = "cbuffer Probe : register(b2) { float4 probeLayer; };\n"
    edits = {
        "return float4(c, alpha);": f"int mode = int(probeLayer.x);\n{branch}\n    return float4(c, alpha);",
        "return float4(1 - occlusion * float3(.55, .595, .63), 1);": "return float4(1,1,1,1);",
        "return float4(c * (surface.w > 0 ? 1 : scatter * smoothstep(.012, .216, energy)), 1);": "return 0;",
    }
    for before, after in edits.items():
        if source.count(before) != 1:
            raise ValueError(f"Expected one output in independent shader: {before}")
        source = source.replace(before, after)
    return header + source


def plan(items, output, source, step, cache=None):
    if not 2 <= step <= 32:
        raise ValueError("Probe spacing must be between 2 and 32")
    text = shader(source.read_text("utf-8-sig"))
    output.mkdir(parents=True, exist_ok=False)
    program = output / "material.hlsl"
    program.write_text(text, encoding="utf-8")
    spec = {"cases": [{key: item[key] for key in ("hash", "card", "reference")} for item in items],
            "views": list(VIEWS), "probeStep": step, "source": str(program.resolve()),
            "entries": ["PS", "ContactPS", "BrightPS"], "layers": list(NAMES),
            "variants": [{"useShader": False}] + [{"parameters": [i]} for i in range(1, len(NAMES))]}
    if cache:
        spec["cache"] = str(cache.resolve())
    write(output / "plan.json", spec)


def layer(folder, view, name, grid):
    if name not in NAMES or view not in VIEWS or grid["layers"] != len(NAMES):
        raise ValueError("Unknown view or material channel")
    file = folder / f"{view}-{NAMES.index(name)}.rgb"
    width, height = grid["width"], grid["height"]
    if not (0 < width <= 1920 and 0 < height <= 1080 and 2 <= grid["step"] <= 32 and
            file.stat().st_size == width * height * 3):
        raise ValueError(f"Invalid material layer {file}")
    return np.memmap(file, "u1", mode="r", shape=(height, width, 3))


def verify(item, folder, rendered, step):
    key = item["hash"]
    info = read(folder / f"{key}.json")
    if info["hash"] != key or info["views"] or set(info["probes"]) != set(VIEWS):
        raise ValueError(f"Not a complete, unscored probe set for {key}")
    count = 0
    hashes = {}
    for view in VIEWS:
        file = rendered / key / f"{view}.png"
        grid = info["probes"][view]
        if grid["step"] != step:
            raise ValueError(f"Probe step changed for {key}")
        with Image.open(file) as image:
            if list(image.size) != item["size"]:
                raise ValueError(f"Incorrect dimensions in {file}")
            pixels = np.asarray(image.convert("RGB"))[::step, ::step]
        for name in NAMES:
            data = layer(folder / key, view, name, grid)
            if name == "baseline" and not np.array_equal(data, pixels):
                raise ValueError(f"Diagnostic baseline does not match the original render: {file}")
        count += pixels.shape[0] * pixels.shape[1]
        hashes[view] = digest(file)
    return {"hash": key, "pixels": count, "renders": hashes}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dataset", type=Path)
    commands = parser.add_subparsers(dest="command", required=True)
    generate = commands.add_parser("plan")
    generate.add_argument("output", type=Path)
    generate.add_argument("--cache", type=Path)
    generate.add_argument("--source", type=Path, default=SOURCE)
    generate.add_argument("--step", type=int, default=3)
    check = commands.add_parser("verify")
    check.add_argument("plan", type=Path)
    check.add_argument("probes", type=Path)
    check.add_argument("renders", type=Path)
    check.add_argument("output", type=Path)
    check.add_argument("--jobs", type=int, default=2)
    args = parser.parse_args()
    items = cases(args.dataset)
    if args.command == "plan":
        plan(items, args.output, args.source, args.step, args.cache)
        return
    spec = read(args.plan)
    if (spec["layers"] != list(NAMES) or [s["hash"] for s in items] != [s["hash"] for s in spec["cases"]]
            or not 2 <= spec["probeStep"] <= 32):
        raise ValueError("Plan and dataset do not match")
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        records = list(pool.map(lambda row: verify(row, args.probes, args.renders, spec["probeStep"]), items))
    result = {"cards": records, "step": spec["probeStep"], "layers": list(NAMES),
              "pixels": sum(row["pixels"] for row in records)}
    write(args.output, result)
    print(f'{len(records)} cards, {len(NAMES)} layers, {result["pixels"]} verified baseline samples')


if __name__ == "__main__":
    main()
