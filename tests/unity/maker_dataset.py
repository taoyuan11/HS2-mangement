"""Pair independent card packages with cached maker screenshots by content, never by file order."""

import argparse
import json
import os
import re
import runpy
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

maker = runpy.run_path(str(Path(__file__).with_name("Compare-Maker.py")))
digest = maker["digest"]
VIEWS = ("front", "side", "back", "face")
IMAGES = tuple(f"{v}{s}.png" for v in VIEWS for s in ("", "-background"))


def read(path):
    return json.loads(path.read_bytes())


def write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(path.suffix + ".tmp")
    tmp.write_text(json.dumps(data, ensure_ascii=False, indent=2, allow_nan=False) + "\n", "utf-8")
    tmp.replace(path)


def independent_cards(root):
    """Do not traverse installations, links or zipmod directories when locating PNGs."""
    root = root.resolve(strict=True)
    for folder, dirs, names in os.walk(root):
        path = Path(folder)
        names_lower = {x.lower() for x in names + dirs}
        if names_lower.intersection({"abdata", "honeyselect2.exe", "studioneov2.exe", "honeyselect2_data"}):
            dirs.clear()
            continue
        dirs[:] = [d for d in dirs if d.lower() != "mods" and not (path / d).is_symlink()
                   and (path / d).resolve() == path / d]
        for name in names:
            card = path / name
            if card.suffix.lower() != ".png" or card.is_symlink() or card.resolve() != card:
                continue
            for parent in card.parents:
                if (parent / "mods").is_dir():
                    if (parent / "mods").resolve() != parent / "mods":
                        raise ValueError(f"Linked mod directory: {parent}")
                    yield card, parent
                    break
                if parent == root:
                    break


def verify_one(item):
    card, package, ref = item
    fixture = read(ref / "fixture.json")
    maker["check_cameras"](fixture, fixture)
    card_hash = fixture["CardHash"]
    if digest(card) != card_hash or fixture["Frames"] != 48:
        raise ValueError(f"Invalid pair: {card}")
    mods = maker["check_package"](ref, package, card_hash)
    hashes = {name: digest(ref / name) for name in ("fixture.json", *IMAGES)}
    record = {
        "hash": card_hash,
        "card": str(card),
        "package": str(package),
        "reference": str(ref),
        "portrait": fixture.get("PortraitOnly", False),
        "size": [fixture["Width"], fixture["Height"]],
        "verified": mods,
        "referenceHashes": hashes,
    }
    # Repeatability is a separate measurement. Keep unstable references in every regression.
    if (ref / "repeatability.json").is_file():
        report = read(ref / "repeatability.json")
        if report["card"] != card_hash or report.get("package", mods) != mods:
            raise ValueError(f"Mismatched repeatability record: {ref}")
        expected = report["sha256"]
        if any(expected[name].upper() != sha for name, sha in hashes.items()) or any(
            digest(ref / ("repeat-" + name)) != expected["repeat-" + name].upper() for name in IMAGES
        ):
            raise ValueError(f"Reference screenshots have changed: {ref}")
        record["repeat"] = {v: report["views"][v] for v in VIEWS}
    return record


def inventory(cards, references, pattern, expected, jobs=2):
    refs = {}
    for folder in references.resolve(strict=True).glob(pattern):
        if not (folder / "fixture.json").is_file():
            continue
        key = read(folder / "fixture.json")["CardHash"].upper()
        if key in refs or not re.fullmatch("[0-9A-F]{64}", key):
            raise ValueError(f"Ambiguous reference set: {folder}")
        refs[key] = folder.resolve(strict=True)
    if not refs or (expected and len(refs) != expected):
        raise ValueError(f"Unexpected reference count: {len(refs)}")
    pairs = {}
    for card, package in independent_cards(cards):
        key = digest(card)
        if key in pairs:
            raise ValueError(f"Duplicate reference card: {card}")
        if key in refs:
            pairs[key] = card, package, refs[key]
    if refs.keys() != pairs.keys():
        raise ValueError(f"Missing cards: {sorted(refs.keys() - pairs.keys())}")
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        items = list(pool.map(verify_one, sorted(pairs.values(), key=lambda row: str(row[0]).casefold())))
    return {"cases": items, "cards": len(items), "verifiedMods": sum(i["verified"]["verifiedMods"] for i in items)}


def cases(path):
    batch = read(path)
    items = batch["cases"]
    if not items or len(items) != batch["cards"] or len({c["hash"] for c in items}) != len(items):
        raise ValueError("Empty, incomplete or duplicate dataset")
    for item in items:
        key = item["hash"]
        package = Path(item["package"]).resolve(strict=True)
        card = Path(item["card"]).resolve(strict=True)
        ref = Path(item["reference"]).resolve(strict=True)
        if not re.fullmatch("[0-9A-F]{64}", key) or not card.is_relative_to(package) or digest(card) != key:
            raise ValueError(f"Invalid card identity: {card}")
        fixture = read(ref / "fixture.json")
        if (fixture["CardHash"] != key or fixture["Frames"] != 48 or fixture["Motion"] != "Idle_00"
                or fixture.get("Software", False) or fixture.get("PortraitOnly", False) != item["portrait"]
                or digest(ref / "fixture.json") != item["referenceHashes"]["fixture.json"]
                or digest(ref / "package.json") != item["verified"]["manifestSha256"]):
            raise ValueError(f"Different camera fixture, package or card: {ref}")
        maker["check_cameras"](fixture, fixture)
    if sum(i["verified"]["verifiedMods"] for i in items) != batch["verifiedMods"]:
        raise ValueError("Dataset mod count changed")
    return items


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cards", type=Path)
    parser.add_argument("references", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--pattern", default="*", help="Subdirectories of references containing fixture.json")
    parser.add_argument("--expect", type=int)
    parser.add_argument("--jobs", type=int, default=2)
    args = parser.parse_args()
    result = inventory(args.cards, args.references, args.pattern, args.expect, args.jobs)
    write(args.output, result)
    print(result["cards"], "packages,", result["verifiedMods"], "verified zipmods")
