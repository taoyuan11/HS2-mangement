"""Verify an inspect-gpu folder run against its source cards, without starting a game."""

import argparse
import hashlib
import json
import math
from pathlib import Path


def read(path):
    return json.loads(path.read_text("utf-8-sig"))


def member(root, name):
    path = (root / name).resolve(strict=True)
    if not path.is_relative_to(root) or not path.is_file():
        raise ValueError(f"Unexpected input path: {name}")
    return path


def validate(source, output, expected=None):
    source, output = source.resolve(strict=True), output.resolve(strict=True)
    archive = read(output / "archive.json")
    cards = archive["cards"]
    if not cards or (expected is not None and expected != len(cards)):
        raise ValueError(f"Unexpected number of cards: {len(cards)}")
    checked, reports = set(), set()
    minima = {}
    review = []
    for entry in cards:
        card = member(source, entry["path"])
        report = member(output, Path(entry["directory"]) / "geometry.json")
        if card.suffix.lower() != ".png" or card in checked or report in reports:
            raise ValueError(f"Duplicate input or invalid card: {card}")
        checked.add(card)
        reports.add(report)
        data = read(report)
        with card.open("rb") as stream:
            digest = hashlib.file_digest(stream, "sha256").hexdigest().upper()
        if not data["builtin"] or digest != entry["hash"] or digest != data["cardHash"]:
            raise ValueError(f"Different card or non-independent scene: {card}")
        if not data["meshes"] or any(m["vertices"] <= 0 for m in data["meshes"]):
            raise ValueError(f"Empty mesh: {card}")
        if not all(math.isfinite(data["size"][k]) and data["size"][k] > 0 for k in "xyz"):
            raise ValueError(f"Invalid character bounds: {card}")
        coverage = data["coverage"]
        views = coverage["views"]
        if set(views) != {"front", "side", "back", "face"}:
            raise ValueError(f"Incomplete views: {card}")
        for angle, counts in views.items():
            total = coverage["width"] * coverage["height"]
            if any(type(n) is not int or n < 0 for n in counts.values()) or sum(counts.values()) != total:
                raise ValueError(f"Invalid pixel counts: {card} ({angle})")
            foreground = total - counts["background"] - counts["mixed"]
            if foreground <= 0:
                raise ValueError(f"No visible foreground: {card} ({angle})")
            minima[angle] = min(minima.get(angle, foreground), foreground)
        # A mask, closed eyes or an outfit implemented as accessories can hide a part.
        # List these separately from empty frames and unresolved package references.
        absent = [part for angle, part in (("face", "head"), ("face", "eyes"), ("front", "clothes"))
                  if views[angle][part] == 0]
        # An absent mod never reaches the asset reader. Keep the catalog diagnostics
        # alongside missing bundles, and distinguish the independent model fallback.
        diagnostics = data["diagnostics"]
        missing = [line for line in diagnostics if "Missing asset bundle:" in line or
                   "Missing MOD asset:" in line or "缺少 MOD ·" in line]
        unmatched = [line for line in diagnostics if "没有对应的内置模型" in line or "没有匹配模型" in line]
        if absent or missing or unmatched:
            review.append({"card": entry["path"], "invisible": absent, "unresolved": missing,
                           "unmatchedModels": unmatched})
    return {"verifiedCards": len(checked), "nonemptyViews": len(checked) * 4, "minimumForeground": minima,
            "unresolvedCards": sum(bool(item["unresolved"]) for item in review),
            "unmatchedModelCards": sum(bool(item["unmatchedModels"]) for item in review),
            "occludedCards": sum(bool(item["invisible"]) for item in review),
            "warnings": archive["warnings"], "review": review}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="Original directory passed to HS2MakerRender")
    parser.add_argument("output", type=Path, help="Directory containing archive.json and card-*/geometry.json")
    parser.add_argument("--expect", type=int, help="Fail if the batch skipped a card or included extra cards")
    args = parser.parse_args()
    print(json.dumps(validate(args.source, args.output, args.expect), ensure_ascii=False, indent=2))
