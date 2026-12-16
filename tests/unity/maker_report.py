"""Join both standalone batches, strict per-view scores and source diagnostics by content hash."""
import argparse
import math
import os
import re
from collections import Counter
from html import escape
from pathlib import Path
from statistics import fmean
from urllib.parse import quote

from PIL import Image, ImageDraw, ImageFont

from maker_dataset import IMAGES, VIEWS, cases, digest, read, write

ABSENT = {"missingMod", "missingBundle", "missingEntry", "missingModel"}
GAPS = ABSENT | {"incompleteMaterial", "unsupported", "unmatched", "invalid"}
MODELS = {"hair", "clothes", "accessory", "head", "body"}
STATES = {"missingMod": "未找到 MOD", "missingBundle": "缺少资源包", "missingEntry": "清单缺少对应条目",
          "missingModel": "包内缺模型", "incompleteMaterial": "材质不完整", "unsupported": "格式或用途未适配",
          "unmatched": "无匹配模型", "invalid": "资源无效"}
ANGLES = dict(zip(VIEWS, ("正面", "侧面", "背面", "面部")))


def folder(prefix, kind):
    return prefix.with_name(prefix.name + "-" + kind)


def checked(root, key, files):
    for name, expected in files.items():
        if Path(name).name != name or digest(root / name) != expected:
            raise ValueError(f"Changed input for {key}: {root / name}")


def score(prefix, item):
    key = item["hash"]
    result = read(folder(prefix, "eval") / (key + ".json"))
    if (result["hash"] != key or result["referenceHashes"] != item["referenceHashes"]
            or result["portrait"] != item["portrait"] or set(result["views"]) != set(VIEWS)
            or set(result["previewHashes"]) != {"fixture.json", "scope.json", *IMAGES,
                                               *(v + "-parts.png" for v in VIEWS)}):
        raise ValueError(f"Mismatched score or hash set: {key}")
    checked(folder(prefix, "mod") / key, key, result["previewHashes"])
    for view in result["views"].values():
        numeric = view["pixels"] > 100 and view["ssim"] >= 0.99 and view["meanChannelError255"] <= 2
        if numeric != view["numericPass"] or not all(map(math.isfinite, (
                view["ssim"], view["meanChannelError255"], view["outline"]["iou"]))):
            raise ValueError(f"Invalid numeric result: {key}")
    return result


def summarize(records, angle=None):
    rows = [(key, view, s) for key, r in records.items()
            for view, s in r["views"].items() if angle is None or view == angle]
    if not rows:
        return {"cards": 0, "views": 0}
    worst = min(rows, key=lambda entry: entry[2]["ssim"])
    values = [s for _, _, s in rows]
    parts = {}
    for part in sorted({k for s in values for k in s["parts"]}):
        regions = [s["parts"][part] for s in values if s["parts"].get(part, {}).get("pixels", 0)]
        count = sum(r["pixels"] for r in regions)
        if count:
            parts[part] = {k: sum(r[k] * r["pixels"] for r in regions) / count for k in ("ssim", "mae")}
            parts[part].update(pixels=count, loss=sum(r["loss"] for r in regions) / len(values))
    return {"cards": len(records), "views": len(values), "passed": sum(s["numericPass"] for s in values),
            "ssim": fmean(s["ssim"] for s in values), "minimum": worst[2]["ssim"],
            "worst": list(worst[:2]), "mae": fmean(s["meanChannelError255"] for s in values),
            "iou": fmean(s["outline"]["iou"] for s in values), "parts": parts}


def compare(before, after):
    pairs = {i: (summarize({i: before[i]}), summarize({i: current})) for i, current in after.items()}
    return {"before": summarize({i: before[i] for i in after}), "after": summarize(after),
            "views": {v: summarize(after, v) for v in VIEWS},
            "degraded": [i for i, (b, a) in pairs.items() if a["ssim"] < b["ssim"] - 1e-6],
            "decreased": [i for i, (b, a) in pairs.items() if a["ssim"] < b["ssim"]],
            "maeIncreased": [i for i, (b, a) in pairs.items() if a["mae"] > b["mae"]],
            "iouDecreased": [i for i, (b, a) in pairs.items() if a["iou"] < b["iou"]]}


def index_batch(root, items, bare):
    entries = read(root / "archive.json")["cards"]
    index = {entry["hash"]: entry for entry in entries}
    if len(entries) != len(index) or set(index) != {item["hash"] for item in items}:
        raise ValueError(f"Duplicate or missing cards: {root}")
    for item in items:
        row = index[item["hash"]]
        if (row["mods"] != (0 if bare else item["verified"]["verifiedMods"])
                or Path(row["directory"]).name != row["directory"]):
            raise ValueError(f"Wrong package in {root}: {item['hash']}")
    return index


def inspect_batch(prefix, items, bare):
    mode = "bare" if bare else "mod"
    root = folder(prefix, mode)
    coverage = folder(prefix, mode + "-coverage")
    renders = index_batch(root, items, bare)
    checks = index_batch(coverage, items, bare)
    results = {}
    for i, item in enumerate(items):
        key = item["hash"]
        entry = root / renders[key]["directory"]
        data = read(coverage / checks[key]["directory"] / "geometry.json")
        scope = read(entry / "scope.json")
        if (not scope["builtin"] or not data["builtin"] or data["cardHash"] != key
                or entry.name != key or read(entry / "fixture.json")["CardHash"] != key
                or any(not (entry / file).is_file() for file in IMAGES)):
            raise ValueError(f"Missing or incompatible output: {entry}")
        results[i] = diagnostics(scope, data["coverage"])
    return results


def diagnostics(scope, coverage):
    errors, flags, blank = [], [], []
    for v in VIEWS:
        counts = coverage["views"][v]
        if sum(counts.values()) != coverage["width"] * coverage["height"]:
            raise ValueError(f"Incomplete coverage mask: {v}")
        if sum(counts.values()) == counts["background"]:
            blank.append(v)
            errors.append("空画面 " + v)
    front, face = (coverage["views"][v] for v in ("front", "face"))
    for label in ("eyes", "head"):
        if not face[label]:
            errors.append("面部掩码为空 " + label)
    if not (front["body"] or front["clothes"]):
        errors.append("正面无躯干或服装像素")
    for label in ("hair", "clothes"):
        if not any(coverage["views"][v][label] for v in VIEWS):
            flags.append("无独立通道，需复查 " + label)
    resources = [a for a in scope["resources"] if a["role"] != "plugin"]
    plugins = [a for a in scope["resources"] if a["role"] == "plugin"]
    gaps = [a for a in resources if a["state"] in GAPS]
    counts = Counter(a["state"] for a in resources)
    replacements = [a for a in resources if a["display"] == "substitute" and a["role"] in MODELS]
    missing = [a for a in resources if a["state"] in ABSENT]
    return {"nonempty": len(VIEWS) - len(blank), "structural": errors, "review": flags,
            "missing": len(missing), "states": counts, "substitutes": len(replacements),
            "substituteRoles": Counter(a["role"] for a in replacements),
            "unmatched": counts["unmatched"] + counts["missingModel"],
            "unshown": sum(a["display"] == "notShown" for a in resources),
            "hidden": sum(a["display"] == "hidden" for a in resources),
            "incomplete": len(gaps), "incompleteMaterial": counts["incompleteMaterial"],
            "plugins": Counter(a["state"] + "/" + a["display"] for a in plugins),
            "accessories": sum(a["role"] == "accessory" for a in resources),
            "issues": [{k: a[k] for k in ("role", "slot", "property", "guid", "id", "category", "bundle",
                                          "model", "state", "substitute", "display", "reason", "advice")}
                       for a in gaps]}


def totals(results):
    fields = ("nonempty", "missing", "unmatched", "incomplete", "incompleteMaterial",
              "substitutes", "unshown", "hidden")
    return {"cards": len(results), **{key: sum(a[key] for a in results.values()) for key in fields},
            **{key: dict(sum((Counter(a[key]) for a in results.values()), Counter()))
               for key in ("states", "substituteRoles", "plugins")},
            **{key + "Cards": [i for i, a in results.items() if a[key]]
               for key in (*fields[1:], "structural", "review")},
            "legacyProblemCards": [i for i, a in results.items() if a["missing"] or a["unmatched"]]}


def describe_failures(previous, scope, supplemented):
    notes = []
    rows = scope["resources"]
    for reason in dict.fromkeys(line.split(" · ")[-1] for line in previous["unresolved"]):
        notes.append(reason)
    for message in previous["unmatchedModels"]:
        m = re.search(r"配饰\s*(\d+)", message)
        asset = next((a for a in rows if m and a["role"] == "accessory" and a["slot"] + 1 == int(m[1])), None)
        if not asset:
            notes.append("待核对 " + message)
            continue
        reference = f'{m[1]} 号配饰 {asset["category"]}/{asset["id"]}'
        if asset["display"] == "substitute":
            reference += " → 独立替代 " + asset["substitute"]
        elif asset["state"] == "unmatched" and not asset["guid"]:
            reference += " 缺少来源 GUID，无独立匹配"
        else:
            reference += " " + asset["state"] + "/" + asset["display"]
        notes.append(reference)
    missing = [a for a in rows if a["state"] in ABSENT]
    for state in sorted({a["state"] for a in missing}):
        affected = [a for a in missing if a["state"] == state]
        description = STATES[state] + f" ×{len(affected)}"
        if supplemented:
            by_property = {a["property"]: a for a in supplemented["resources"]}
            restored = [a for a in affected if (b := by_property.get(a["property"]))
                        and a["guid"] == b["guid"] and (a["category"], a["id"]) == (b["category"], b["id"])
                        and b["state"] == "loaded" and b["display"] in ("original", "applied")]
            description += f"，另补后加载并显示 {len(restored)}/{len(affected)}"
        notes.append(description)
    return "；".join(notes) or "检查原始记录"


def groups(records, mod, items, before):
    tests = {
        "全部": lambda i: True,
        "全身": lambda i: not items[i]["portrait"],
        "肖像": lambda i: items[i]["portrait"],
        "旧口径无缺件": lambda i: not (mod[i]["missing"] or mod[i]["unmatched"]),
        "旧口径缺件": lambda i: mod[i]["missing"] or mod[i]["unmatched"],
        "C 未检出资源问题": lambda i: not mod[i]["incomplete"],
        "有缺件或材质与适配问题": lambda i: mod[i]["incomplete"],
        "D 缺包或清单": lambda i: mod[i]["missing"],
        "E 缺模型或材质": lambda i: mod[i]["incompleteMaterial"] or mod[i]["unmatched"],
        "F 至少十件配饰": lambda i: mod[i]["accessories"] >= 10,
        "G 有外观扩展数据": lambda i: bool(mod[i]["plugins"]),
        "初始缺件": lambda i: before[i]["missing"] or before[i]["unmatched"],
        "初始无缺件": lambda i: not (before[i]["missing"] or before[i]["unmatched"]),
    }
    return {name: compare(before, {i: record for i, record in records.items() if test(i)})
            for name, test in tests.items()}


def relative(path, root):
    try:
        return quote(Path(os.path.relpath(path, root)).as_posix())
    except ValueError:  # Windows drive letters differ.
        return path.resolve().as_uri()


def visuals(output, items, before, current, extra, rows):
    """Make self-contained comparison sheets. The score always uses the original resolution."""
    cell, height, banner = 384, 312, 24
    columns = ("Cover", "PNG", "MOD", "Reference")
    sheets = output / "images"
    sheets.mkdir(parents=True, exist_ok=True)
    font = ImageFont.truetype("arial.ttf", 16) if os.name == "nt" else ImageFont.load_default()
    html = ['<!doctype html><meta charset="utf-8"><title>独立渲染逐卡复查</title>',
            '<style>body{font:16px/1.5 system-ui;background:#15161b;color:#ddd;margin:2% 5%}'
            'img{width:100%;height:auto}a{color:#b4d6ff;text-decoration:none}'
            'nav{background:#15161b;position:sticky;top:0}figure{margin:1em 0}'
            'article{display:none}article:target{display:block}article:target~p{display:none}</style>',
            '<nav>选择卡片编号　' + " ".join(f'<a href="#c{i}">{i:02}</a>' for i in range(len(items))) +
            '</nav>']
    for i, item in enumerate(items):
        key = item["hash"]
        root = folder(current, "mod") / key
        old = folder(before, "mod") / key
        card = Path(item["card"])
        bare = folder(current, "bare") / key
        ref = Path(item["reference"])
        title = escape(Path(item["package"]).name)
        html += [f'<article id="c{i}"><h2>{i:02}　{title}</h2>',
                 f'<a href="{relative(root / "scope.json", output)}">素材诊断</a>　'
                 f'<a href="{relative(folder(current, "eval") / (key + ".json"), output)}">逐像素统计</a>']
        canvas = Image.new("RGB", (cell * len(columns), (height + banner) * len(VIEWS)), "#18191e")
        draw = ImageDraw.Draw(canvas)
        delta = Image.new("RGB", (cell * len(columns), height + banner), "#18191e")
        delta_text = ImageDraw.Draw(delta)
        for line, view in enumerate(VIEWS):
            y = line * (height + banner)
            image = view + ".png"
            images = (card, bare / image, root / image, ref / image)
            links = [(old / image, "修改前"), (bare / image, "纯 PNG"), (root / image, "随卡 MOD"), (ref / image, "参考")]
            if extra and "supplement" in rows[i]:
                links.append((folder(extra, "mod") / key / image, "另补素材"))
            metrics = rows[i]["views"][view]
            html.append(ANGLES[view] + f'　SSIM {metrics["ssim"]:.6f}　' + "　".join(
                f'<a href="{relative(path, output)}">{title}</a>' for path, title in links) + '<br>')
            for col, (name, path) in enumerate(zip(columns, images)):
                with Image.open(path) as src:
                    if col and list(src.size) != item["size"]:
                        raise ValueError(f"Image size changed: {path}")
                    rgb = src.convert("RGB")
                    rgb.thumbnail((cell, height), Image.Resampling.LANCZOS)
                    x = col * cell
                    draw.text((x + 8, y + 1), f"{i:02} {view} / {name}", fill="#c6defa", font=font)
                    canvas.paste(rgb, (x + (cell-rgb.width)//2, y + banner + (height-rgb.height)//2))
                    if col == 2:
                        with Image.open(old / image) as b:
                            b = b.convert("RGB")
                            b.thumbnail((cell, height), Image.Resampling.LANCZOS)
                            for offset, bmp, label in ((0, b, "Before"), (height//2, rgb, "After")):
                                bmp.thumbnail((cell, height//2), Image.Resampling.LANCZOS)
                                left = line * cell
                                delta_text.text((left+4, 0), f"{i:02} {view} / Before + After", fill="#c6defa", font=font)
                                delta.paste(bmp, (left+(cell-bmp.width)//2, banner+offset))
        for name, bmp, label in (("compare", canvas, "封面　|　纯 PNG　|　随卡 MOD　|　实机参考"),
                                 ("change", delta, "上排为修改前，下排为本轮随卡结果")):
            path = sheets / f"{i:02}-{name}.jpg"
            bmp.save(path, quality=95, subsampling=0)
            html.append(f'<figure><figcaption>{label}</figcaption><a href="{relative(path, output)}">'
                        f'<img loading="lazy" src="{relative(path, output)}" alt="{label}"></a></figure>')
        html.append("</article>")
    html.append("<p>选择编号后可查看四视角对照图、全分辨率原图和逐卡诊断。对照图不参与评分。</p>")
    (output / "gallery.html").write_text("\n".join(html), encoding="utf-8")


def metrics_line(label, row):
    if not row["views"]:
        return f"| {label} | 0 | — | — | — | — | — | — |"
    return (f'| {label} | {row["cards"]} | {row["passed"]}/{row["views"]} | {row["ssim"]:.6f} | '
            f'{row["minimum"]:.6f} | {row["worst"][0]} {ANGLES[row["worst"][1]]} | '
            f'{row["mae"]:.4f} | {row["iou"]:.6f} |')


def ids(values):
    return "、".join(str(i) for i in values) or "无"


def markdown(report):
    main = report["groups"]["全部"]
    table = ["| 输入或视角 | 卡数 | 严格通过 | 平均 SSIM | 最低 SSIM | 最低样本 | MAE（0–255） | 轮廓 IoU |",
             "| --- | ---: | ---: | ---: | ---: | --- | ---: | ---: |"]
    lines = ["# 独立人物预览回归", "",
             f'本次 {report["stage"]} 对照 {report["baseline"]}，索引从 0 开始。'
             f'共 {main["after"]["cards"]} 张卡及 {report["mods"]} 条随卡 MOD 记录。'
             '采用原始参考图、遮罩、相机和逐视角阈值 SSIM ≥ 0.99 且 MAE ≤ 2/255。'
             '只有随卡输入与参考成对评分。另补文件组独立列出，不计入主结果。', "",
             "[逐卡彩色对照](gallery.html#c0) · [详细数据](report.json)", "", *table,
             metrics_line("修改前", main["before"])]
    for label, group in report["groups"].items():
        lines.append(metrics_line(label, group["after"]))
    for key, view in main["views"].items():
        lines.append(metrics_line(ANGLES[key], view))
    if "supplement" in report:
        extra = report["supplement"]
        lines += [metrics_line("另补组的基线", extra["before"]), metrics_line("另补后", extra["after"])]
    lines += ["", "初始分组沿用基线缺引用与无匹配模型的并集。旧口径分组用当前缺引用与未匹配模型统计。"
              "C 组进一步要求未发现不完整材质或未适配原件。内置替代项、未适配插件另计，C 组并不保证原作一致。"
              "D、E、F、G 可重叠。A 组内置及 I 组额外男卡需另行验证，H 组需未参与拟合的新卡与有效参考。", "",
              f'四视角平均 SSIM 有下降的卡共 {len(main["decreased"])} 张，'
              f'其中超过 0.000001 的有 {len(main["degraded"])} 张，编号为 {ids(main["degraded"])}。'
              f'另有 {len(main["maeIncreased"])} 张 MAE 增长，{len(main["iouDecreased"])} 张 IoU 下降。', "",
              "## 资源和显示完整性", "",
              "| 输入 | 非空视角 | 缺引用数 / 卡 | 无匹配模型数 / 卡 | 材质不全数 / 卡 | 替代模型引用 | 未显示 | 主动隐藏 | 结构告警卡 |",
              "| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |"]
    for mode, name in (("bare", "B 纯 PNG"), ("mod", "随卡 MOD")):
        a = report[mode]
        fields = " | ".join(f'{a[k]} / {len(a[k+"Cards"])}' for k in ("missing", "unmatched", "incompleteMaterial"))
        lines.append(f'| {name} | {a["nonempty"]} | {fields} | {a["substitutes"]} | {a["unshown"]} | '
                     f'{a["hidden"]} | {len(a["structuralCards"])} |')
    lines += ["", "结构告警只检查 720p 诊断帧空画面、面部缺头像素或眼睛像素和正面同时缺躯干与服装。"
              "头发与服装有时合并在配饰中，缺独立通道仅提示复查。未显示、替代和资源问题可能属于同一引用，不可相加。"
              "替代模型按槽位引用计，含基础头部，不按网格或三角形重复计数。", ""]
    for mode, name in (("bare", "纯 PNG"), ("mod", "随卡 MOD")):
        a = report[mode]
        lines.append(f'- {name}的结构告警编号为 {ids(a["structuralCards"])}，需复查通道的编号为 {ids(a["reviewCards"])}。'
                     f'缺引用或无匹配共 {len(a["legacyProblemCards"])} 张。')
    if report["review"]:
        review = report["review"]
        lines.append(f'- 已记录人工检查 {len(review)} 张，严重异常 {sum(a["severe"] for a in review.values())} 张。')
        lines.extend(f'- {i} 号 {"严重" if a["severe"] else "观察"} · {a["note"]}' for i, a in review.items())
    else:
        lines += ["- 未导入人工复查记录，不能据结构告警推断严重视觉异常总数。"]
    lines += ["", "## 部件误差", "", "按部件掩码统计，SSIM 与 MAE 按有效像素数加权，损失为各视角平均。", "",
              "| 部件 | 修改前 MAE | 本轮 MAE | 本轮 SSIM | 修改前损失 | 本轮损失 |",
              "| --- | ---: | ---: | ---: | ---: | ---: |"]
    for part, stats in sorted(main["after"]["parts"].items(), key=lambda e: -e[1]["loss"]):
        b = main["before"]["parts"].get(part, {})
        lines.append(f'| {part} | {b.get("mae", 0):.4f} | {stats["mae"]:.4f} | {stats["ssim"]:.6f} | '
                     f'{b.get("loss", 0):.6f} | {stats["loss"]:.6f} |')
    lines += ["", "## 初始问题卡逐张核验", "",
              "补充组以逻辑路径、原始引用键和加载状态核验。没有实际文件时保留缺失状态。", ""]
    for i, card in report["cards"].items():
        if "reviewedIssue" in card:
            lines.append(f'- [{i:02}](gallery.html#c{i})　{card["reviewedIssue"]}')
    lines += ["", "## 全部样本", "", "编号链接至四列原图缩略对照，卡名链接至修改前后对照。", "",
              "| 编号 | 卡名 | 原 SSIM | 本轮 SSIM | 变化 | 最低 SSIM | MAE | IoU | 缺引用 | 替代 | 无匹配 |",
              "| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |"]
    for i, card in report["cards"].items():
        a, b, res = card["after"], card["before"], card["mod"]
        title = re.sub(r"([|\\\[\]])", r"\\\1", card["name"])
        lines.append(f'| [{i:02}](images/{i:02}-compare.jpg) | [{title}](images/{i:02}-change.jpg) | '
                     f'{b["ssim"]:.6f} | {a["ssim"]:.6f} | {a["ssim"] - b["ssim"]:+.6f} | {a["minimum"]:.6f} | '
                     f'{a["mae"]:.4f} | {a["iou"]:.6f} | {res["missing"]} | {res["substitutes"]} | {res["unmatched"]} |')
    return "\n".join(lines) + "\n"


def build(args):
    items = cases(args.dataset)
    if args.expect is not None and len(items) != args.expect:
        raise ValueError("Unexpected card count")
    for item in items:
        checked(Path(item["reference"]), item["hash"], item["referenceHashes"])
    mod = inspect_batch(args.stage, items, False)
    bare = inspect_batch(args.stage, items, True)
    before = {i: score(args.before, item) for i, item in enumerate(items)}
    after = {i: score(args.stage, item) for i, item in enumerate(items)}
    extra = {}
    if args.supplement:
        selected = read(folder(args.supplement, "mod") / "archive.json")["cards"]
        hashes = {entry["hash"] for entry in selected}
        extra = {i: score(args.supplement, item) for i, item in enumerate(items) if item["hash"] in hashes}
        if not extra or len(extra) != len(selected):
            raise ValueError("Invalid supplemental batch")
    original = read(folder(args.before, "mod-coverage").with_suffix(".json"))["review"]
    review = read(args.review) if args.review else {}
    if args.review and (review["stage"] != args.stage.name or any(
            k not in {item["hash"] for item in items} or not isinstance(v["severe"], bool) or not v["note"]
            for k, v in review["cards"].items())):
        raise ValueError("Review has a different stage, card or invalid assessment")
    report = {"stage": args.stage.name, "baseline": args.before.name,
              "mods": sum(item["verified"]["verifiedMods"] for item in items),
              "groups": groups(after, mod, items, before), "mod": totals(mod), "bare": totals(bare),
              "review": {}, "cards": {}}
    if extra:
        report["supplement"] = compare(before, extra)
    for i, item in enumerate(items):
        key = item["hash"]
        row = report["cards"][i] = {"hash": key, "name": Path(item["package"]).name,
                                    "before": summarize({i: before[i]}), "after": summarize({i: after[i]}),
                                    "views": {v: summarize({i: after[i]}, v) for v in VIEWS},
                                    "mod": mod[i], "bare": bare[i]}
        if key in review.get("cards", {}):
            report["review"][i] = review["cards"][key]
        supplements = None
        if i in extra:
            row["supplement"] = summarize({i: extra[i]})
            supplements = read(folder(args.supplement, "mod") / key / "scope.json")
        previous = [r for r in original if Path(item["card"]).as_posix().endswith("/" + Path(r["card"]).as_posix())]
        if previous:
            if len(previous) != 1:
                raise ValueError("Ambiguous issue record")
            scope = read(folder(args.stage, "mod") / key / "scope.json")
            row["reviewedIssue"] = describe_failures(previous[0], scope, supplements)
    if sum("reviewedIssue" in row for row in report["cards"].values()) != len(original):
        raise ValueError("Initial problem list was not fully matched")
    args.output.mkdir(parents=True, exist_ok=True)
    visuals(args.output, items, args.before, args.stage, args.supplement, report["cards"])
    write(args.output / "report.json", report)
    (args.output / "REPORT.md").write_text(markdown(report), encoding="utf-8")
    print(metrics_line(args.stage.name, report["groups"]["全部"]["after"]))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dataset", type=Path)
    parser.add_argument("stage", type=Path, help="Common prefix of -mod, -bare, -eval and -{mod,bare}-coverage")
    parser.add_argument("output", type=Path)
    parser.add_argument("--before", type=Path, required=True)
    parser.add_argument("--supplement", type=Path)
    parser.add_argument("--review", type=Path, help="Manual review keyed by stage and card hashes")
    parser.add_argument("--expect", type=int)
    build(parser.parse_args())
