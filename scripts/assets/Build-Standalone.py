"""编译 CC0 模型、标记点和形变，开发时运行。正式版直接读取版本库内的产物。"""

from pathlib import Path
from urllib.request import urlopen
import hashlib, json, io, math, struct, zipfile, re, posixpath, zlib
from collections import defaultdict
from PIL import Image, ImageDraw, ImageFilter
import msgpack

root = Path(__file__).resolve().parents[2]
cache = root / "artifacts/standalone"
cache.mkdir(exist_ok=True, parents=True)
out = root / "src/HS2Manager.NativeScene/Resources/Standalone"
out.mkdir(exist_ok=True, parents=True)
commit = "a8bc2d54ff0ac92e78ff71431b1023eda42bf482"
face = """head-scale-horiz-incr head-trans-forward head-scale-vert-incr chin-prognathism-incr head-square
chin-width-incr chin-jaw-drop-incr chin-prominent-incr head-triangular chin-height-incr chin-triangle chin-height-incr chin-prognathism-incr
cheek-trans-up cheek-inner-incr cheek-volume-incr cheek-trans-up cheek-bones-incr cheek-volume-incr
eye-trans-up eye-trans-out eye-push1-out eye-scale-incr eye-height2-incr eye-eyefold-angle-up eye-push2-out eye-epicanthus-out eye-scale-incr eye-corner1-up eye-corner2-up eye-eyefold-up eye-height1-incr
nose-trans-up nose-trans-forward nose-base-up nose-scale-horiz-incr nose-hump-incr nose-width1-incr nose-curve-convex nose-nostrils-width-incr nose-base-up nose-flaring-incr nose-nostrils-angle-up nose-width3-incr nose-point-up nose-septumangle-incr nose-point-width-incr
mouth-trans-up mouth-scale-horiz-incr mouth-scale-vert-incr mouth-trans-forward mouth-upperlip-volume-incr mouth-lowerlip-volume-incr mouth-angles-up
ear-scale-incr ear-rot-forward ear-wing-incr ear-flap-incr ear-lobe-incr""".split()
body = """upperlegs-height-incr torso-muscle-pectoral-incr torso-trans-up torso-scale-depth-incr torso-scale-horiz-incr torso-vshape-incr torso-muscle-pectoral-incr torso-muscle-pectoral-incr torso-muscle-pectoral-incr
head-scale-vert-incr neck-scale-horiz-incr neck-scale-depth-incr torso-vshape-incr upperarm-shoulder-muscle-incr torso-scale-horiz-incr torso-scale-depth-incr stomach-tone-incr torso-scale-depth-incr
hip-waist-up hip-scale-horiz-incr hip-scale-depth-incr hip-scale-horiz-incr hip-scale-depth-incr buttocks-volume-incr pelvis-tone-incr
upperleg-fat-incr upperleg-muscle-incr lowerleg-fat-incr lowerleg-scale-horiz-incr upperarm-shoulder-muscle-incr upperarm-fat-incr lowerarm-fat-incr torso-muscle-pectoral-incr""".split()
assert len(face) == 59 and len(body) == 33


def get(name, source):
    dest = cache / name
    if not dest.exists():
        data = urlopen(source, timeout=90).read()
        dest.write_bytes(data)
    return dest.read_bytes()


tree = json.loads(
    get(
        "tree",
        "https://api.github.com/repos/makehumancommunity/makehuman/git/trees/" + commit + "?recursive=1",
    )
)
assert tree["sha"] == commit
paths = {Path(e["path"]).stem: e for e in tree["tree"] if e["path"].endswith((".target", "/base.obj"))}
for e in tree["tree"]:
    if "/expression/units/asian/" in e["path"]:
        paths[Path(e["path"]).stem] = e
repo = zipfile.ZipFile(
    io.BytesIO(
        get(
            "makehuman.zip",
            "https://codeload.github.com/makehumancommunity/makehuman/zip/" + commit,
        )
    )
)


def fetch(name):
    record = paths[name]
    data = repo.read("makehuman-" + commit + "/" + record["path"])
    assert hashlib.sha1(b"blob %d\0" % len(data) + data).hexdigest() == record["sha"]
    return data.decode().splitlines()


body[1] = "female-young-averagemuscle-averageweight-maxcup-averagefirmness"
body[8] = "female-young-averagemuscle-averageweight-averagecup-maxfirmness"
names = ["asian-male-young", "asian-female-young"] + face + body
keys = [(k,) if k in paths else ("l-" + k, "r-" + k) for k in names]
keys.append(("eye-left-closure", "eye-right-closure"))
unique = sorted(set(k for pair in keys for k in pair))
files = {k: fetch(k) for k in unique}

archive = get(
    "system.zip",
    "https://files.makehumancommunity.org/asset_packs/makehuman_system_assets/makehuman_system_assets_cc0.zip",
)
assert hashlib.sha256(archive).hexdigest() == "b542127a8e25547c7c29c19f2d1d2adb9a664c80396ecd694095dbc8028a0107"
z = zipfile.ZipFile(io.BytesIO(archive))


def pack(fmt, rows):
    f = struct.Struct("<" + fmt)
    return b"".join(f.pack(*r) for r in rows)


def obj(lines):
    points, uv, groups = [], [], {}
    name = ""
    for line in lines:
        row = line.split()
        if not row:
            continue
        if row[0] == "v":
            points.append(tuple(map(float, row[1:4])))
        if row[0] == "vt":
            uv.append(tuple(map(float, row[1:3])))
        if row[0] == "g":
            name = row[1]
        if row[0] == "f":
            f = [tuple(int(n or "1") - 1 for n in (v + "//").split("/")[:2]) for v in row[1:]]
            for i in range(1, len(f) - 1):
                groups.setdefault(name, []).append([f[0], f[i], f[i + 1]])
    return points, uv, groups


base, uv, groups = obj(fetch("base"))


def inset_mouth():
    # 面部滑块会分别改变鼻翼和嘴唇的深度。只给口腔内壁留出形变空间，保持唇缘接缝及外表面不动。
    inside, outside = set(), set()
    for face in groups["body"]:
        for i, t in face:
            u, v = uv[t]
            (inside if u > 0.75 and v < 0.15 else outside).add(i)
    for i in inside - outside:
        x, y, z = base[i]
        weight = min(1, max(0, (y - 6.63) / 0.15)) * min(1, max(0, (z - 1) / 0.3))
        base[i] = (x, y, z - 0.10 * weight)


inset_mouth()


def skin_weights():
    # 按关节功能合并 CC0 的细分骨骼。编号和独立预览骨架顺序一致，挂点不参与蒙皮。
    data = json.loads(repo.read("makehuman-" + commit + "/makehuman/data/rigs/default_weights.mhw"))
    assert data["license"] == "CC0"
    rows = [defaultdict(float) for _ in base]
    for name, weights in data["weights"].items():
        side = 5 if name.endswith(".L") else 11
        if name.startswith(("pelvis", "root", "spine04", "spine05")):
            joint = 0
        elif name == "spine03":
            joint = 1
        elif name.startswith(("spine", "breast", "clavicle", "shoulder")):
            joint = 2
        elif name.startswith("neck"):
            joint = 3
        elif name.startswith("upperarm"):
            joint = side
        elif name.startswith("lowerarm"):
            joint = side + 1
        elif name.startswith(("wrist", "metacarpal", "finger")):
            joint = side + 2
        elif name.startswith("upperleg"):
            joint = side + 3
        elif name.startswith("lowerleg"):
            joint = side + 4
        elif name.startswith(("foot", "toe")):
            joint = side + 5
        else:
            joint = 4
        for i, value in weights:
            rows[i][joint] += value
    result = []
    for row in rows:
        pairs = sorted(row.items(), key=lambda p: -p[1])[:4]
        pairs += [(0, 0)] * (4 - len(pairs))
        indices, weights = zip(*pairs)
        total = sum(weights) or 1
        result.append((*indices, *(w / total for w in weights)))
    return pack("4B4f", result)


joints = {
    name[6:]: sorted({v[0] for f in faces for v in f}) for name, faces in groups.items() if name.startswith("joint-")
}
shapes = []
for pair in keys:
    delta = []
    for k in pair:
        for line in files[k]:
            if line.strip() and not line.startswith("#"):
                i, x, y, zv = line.split()
                delta.append((int(i), float(x), float(y), float(zv)))
    shapes.append(pack("I3f", delta))


def texture(path, size):
    image = Image.open(io.BytesIO(z.read(path))).convert("RGBA")
    return image.resize((size, size), Image.Resampling.LANCZOS).tobytes()


def mesh(uvs, faces):
    ids, verts, indices = {}, [], []
    for face in faces:
        for vert, t in face:
            if (vert, t) not in ids:
                ids[vert, t] = len(verts)
                u, v = uvs[t]
                verts.append((vert, u, 1 - v))
            indices.append((ids[vert, t],))
    return {"vertices": pack("I2f", verts), "indices": pack("I", indices)}


parts, textures = {}, {}
for name in [
    "hair/bob02",
    "hair/short01",
    "hair/long01",
    "hair/ponytail01",
    "hair/bob01",
    "hair/short02",
    "hair/short03",
    "hair/short04",
    "hair/braid01",
    "hair/afro01",
    "clothes/male_casualsuit03",
    "clothes/female_casualsuit01",
    "clothes/female_casualsuit02",
    "clothes/male_casualsuit02",
    "clothes/female_elegantsuit01",
    "clothes/male_elegantsuit01",
    "clothes/female_sportsuit01",
    "clothes/male_casualsuit04",
    "clothes/shoes04",
    "clothes/shoes05",
    "clothes/fedora01",
    *("eyebrows/eyebrow%03d" % i for i in range(1, 13)),
    *("eyelashes/eyelashes%02d" % i for i in range(1, 5)),
    "eyes/high-poly",
]:
    source = next(n for n in z.namelist() if n.startswith(name + "/") and n.endswith(".mhclo"))
    content = z.read(source).decode()
    assert "CC0" in content

    def rel(k):
        return posixpath.normpath(name + "/" + re.search("^" + k + r"\s+(\S+)", content, re.M)[1])

    points, tex, faces = obj(z.read(rel("obj_file")).decode().splitlines())
    triangles = [f for group in faces.values() for f in group]
    data = mesh(tex, triangles)
    uvs = tex
    links = []
    for row in re.split(r"\nverts[^\n]*\n", content)[1].split("delete_verts")[0].splitlines():
        if not row.strip() or not row.strip()[0].isdigit():
            continue
        a = row.split()
        if len(a) == 1:
            a = [a[0], "0", "0", "1", "0", "0", "0", "0", "0"]
        links.append((*map(int, a[:3]), *map(float, a[3:])))
    assert len(links) == len(points), name
    data["links"] = pack("3I6f", links)
    mat = rel("material")
    tex = re.search(r"^diffuseTexture\s+(\S+)", z.read(mat).decode(), re.M)[1]
    key = name.split("/")[-1]
    size = 512
    textures[key] = texture(posixpath.normpath(posixpath.dirname(mat) + "/" + tex), size)
    data["texture"] = key
    data["scale"] = []
    for axis in "xyz":
        a, b, distance = re.search("^" + axis + r"_scale\s+(\d+)\s+(\d+)\s+([0-9.]+)", content, re.M).groups()
        data["scale"].append([int(a), int(b), float(distance)])
    removed = set()
    if "delete_verts" in content:
        for a, b in re.findall(r"(\d+)(?:\s*-\s*(\d+))?", content.split("delete_verts")[1]):
            removed.update(range(int(a), int(b or a) + 1))
    data["hide"] = sorted(removed)
    if "suit" in key:
        # 按连通分量拆分，腰带等小件与下装一起显示。
        parent = list(range(len(points)))

        def component(i):
            while parent[i] != i:
                i = parent[i]
            return i

        for f in triangles:
            for v in f[1:]:
                parent[component(v[0])] = component(f[0][0])
        tops = {component(i) for i, pt in enumerate(points) if pt[1] > 3}
        for slot in (0, 1):
            part = mesh(
                uvs,
                [f for f in triangles if int(component(f[0][0]) not in tops) == slot],
            )
            assert part["indices"], (name, slot)
            part["texture"] = data["texture"]
            part["links"] = data["links"]
            part["scale"] = data["scale"]
            part["hide"] = [i for i in sorted(removed) if int(base[i][1] < 0.9) == slot]
            parts[key + "_" + str(slot)] = part
    else:
        parts[key] = data

for name, upper in [("head", True), ("body", False)]:
    parts[name] = mesh(
        uv,
        [f for f in groups["body"] if (sum(base[v[0]][1] for v in f) / 3 > 5.85) == upper],
    )
raw = {
    "version": 2,
    "joints": joints,
    "base": pack("3f", base),
    "weights": skin_weights(),
    "shapes": shapes,
    "parts": parts,
    "textures": textures,
}
for sex in ["female", "male"]:
    image = Image.frombytes(
        "RGBA",
        (1024, 1024),
        texture(
            "skins/young_asian_" + sex + "/young_lightskinned_" + sex + "_diffuse3.png",
            1024,
        ),
    )
    # 柔化强光照片中的细碎阴影，保留唇线、眼角等细节供实时光照使用。
    image = Image.blend(image, image.filter(ImageFilter.GaussianBlur(1.35)), 0.52)

    # 从模型表面裁出内搭轮廓。跨过衣缘的三角形在 UV 上插值，避免以整面取舍形成锯齿。
    def lining(distance, color):
        layer = Image.new("L", (2048, 2048))
        draw = ImageDraw.Draw(layer)
        for face in groups["body"]:
            points = [(uv[t], distance(abs(base[i][0]), *base[i][1:])) for i, t in face]
            clipped = []
            for j, ((u, v), side) in enumerate(points):
                (a, b), prev = points[j - 1]
                if (side < 0) != (prev < 0):
                    w = side / (side - prev)
                    clipped.append((u + w * (a - u), v + w * (b - v)))
                if side >= 0:
                    clipped.append((u, v))
            if len(clipped) >= 3:
                draw.polygon(
                    [(round(u * 2047), round((1 - v) * 2047)) for u, v in clipped],
                    fill=255,
                    outline=255,
                    width=2,
                )
        mask = layer.filter(ImageFilter.MaxFilter(3)).resize(image.size, Image.Resampling.LANCZOS)
        image.paste(color, mask=mask)
        return mask

    def neckline(x, y, z):
        # 内搭沿胸廓下缘收口，侧缝平滑衔接后背，避免从短上装底部露出一圈色带。
        front = max(0.0, min(1.0, (z + 0.25) / 0.95))
        cup = 4.15 - 0.26 * max(0, 1 - x * 1.7) - 0.57 * math.exp(-((x / 0.24) ** 2))
        top = 3.81 + (cup - 3.81) * front
        hem = 3.08 - front * 0.10 * math.exp(-(((x - 0.76) / 0.57) ** 2))
        return min(y - hem, top - y, 1.83 - x)

    def shorts(x, y, z):
        seam = min(x, 1.57)
        front = max(0.0, min(1.0, (z + 0.58) / 1.07))
        hem = -0.58 + (0.53 + 0.15 * front) * seam
        return min(y - hem, 0.51 + 0.2 * seam - y, 2.3 - x)

    upper = lining(neckline, (46, 51, 62, 255))
    lower = lining(shorts, (40, 44, 53, 255))
    # 保留内搭边缘的覆盖率，实时换色只改变已有布料，皮肤底图始终包含内搭。
    textures["lining"] = Image.merge("LA", (upper, lower)).tobytes()
    textures[sex] = image.tobytes()


def brocade():
    """独立立领裙的卷草纹样，灰度保留给人物卡的配色通道。"""
    layer = Image.new("L", (2048, 2048))
    draw = ImageDraw.Draw(layer)

    def line(points, value=235, width=2):
        draw.line([(round(x * 2), round(y * 2)) for x, y in points], value, 2 * width, joint="curve")

    def petal(x, y, angle, length, width):
        outline = []
        for i in range(33):
            t = math.tau * i / 32
            u = (1 - math.cos(t)) * length * 0.5
            v = math.sin(t) * width * (0.70 + 0.30 * math.cos(t))
            outline.append(
                (x + u * math.cos(angle) - v * math.sin(angle), y + u * math.sin(angle) + v * math.cos(angle))
            )
        draw.polygon([(round(a * 2), round(b * 2)) for a, b in outline], 145)
        line(outline, 250)
        line([(x, y), (x + length * 0.74 * math.cos(angle), y + length * 0.74 * math.sin(angle))], 65, 1)

    def flower(x, y, scale):
        for k in range(8):
            petal(x, y, k * math.pi / 4 + 0.38, 32 * scale, 9 * scale)
        for k in range(5):
            petal(x, y, k * math.tau / 5, 15 * scale, 6 * scale)
        draw.ellipse((x * 2 - 7, y * 2 - 7, x * 2 + 7, y * 2 + 7), 255, 65, 2)

    def scroll(x, y, sign, r):
        p = []
        for j in range(73):
            a = (j / 72) * math.tau * 1.48
            radius = r * (1 - 0.92 * j / 72)
            p.append((x + sign * (r - radius * math.cos(a)), y + radius * math.sin(a)))
        line(p, 100, 6)
        line(p, 242, 3)
        for j in (7, 14, 20, 37):
            a, b = p[j]
            c, d = p[j + 1]
            petal(a, b, math.atan2(d - b, c - a) + sign * 0.85, r * 0.64, r * 0.19)

    for origin, amp, phase in [(512, 101, 0.3), (117, 44, 1.2), (890, 53, 0.1)]:
        path = [(origin + amp * math.sin(y * 0.0106 + phase), y) for y in range(24, 1020)]
        line(path, 83, 6)
        line(path, 233, 2)
        for k, y in enumerate(range(90, 968, 67)):
            x = path[y - 24][0]
            sign = 1 if (k % 2) else -1
            scroll(x, y, sign, 24 + 7 * (k % 3))
            if k % 3 == 1:
                flower(x, y, 0.84 + (k % 2) * 0.4)
    # 对襟滚边、枝蔓和下摆的左右连续回纹。
    for sign in [-1, 1]:
        neck = [(512 + sign * 130 * (y / 203) ** 1.7, 33 + y) for y in range(203)]
        line(neck, 61, 7)
        line(neck, 216, 3)
        for i, y in enumerate(range(55, 221, 47)):
            x = neck[y - 33][0]
            scroll(x, y, sign, 15 + 3 * (i % 2))
            if i == 2:
                flower(x, y + 7, 0.66)
        for x, y, r in [(49, 365, 32), (39, 408, 17), (104, 716, 32), (53, 805, 31), (42, 875, 26)]:
            scroll(512 + sign * x, y, -sign, r)
        for i in range(6):
            scroll(512 + sign * (12 + 41 * i), 943 + 10 * (-1) ** i, sign, 18)
            if i % 2:
                flower(512 + sign * (12 + 41 * i), 958, 0.64)
        for x, y, sc in [(76, 375, 0.58), (88, 751, 0.93), (115, 840, 1.28), (51, 913, 0.86)]:
            flower(512 + sign * x, y, sc)
    for y, w in [(7, 3), (17, 1), (59, 2), (1005, 1), (1015, 3)]:
        line([(0, y), (1024, y)], 240, w)
    return layer.resize((1024, 1024), Image.Resampling.LANCZOS).tobytes()


textures["brocade"] = brocade()


def save(name, obj):
    data = msgpack.packb(obj, use_bin_type=True, use_single_float=True)
    assert len(data) <= 64 * 1024 * 1024
    compressed = zlib.compressobj(level=7, wbits=-15)
    payload = compressed.compress(data) + compressed.flush()
    (out / name).write_bytes(b"HSM2" + struct.pack("<I", len(data)) + payload)


save("character.hsm", raw)
print("model", len(base), "points", len(parts), "parts")
for key in (
    "ground",
    "pelvis",
    "neck",
    "head",
    "l-eye",
    "l-shoulder",
    "l-elbow",
    "l-hand",
    "l-upper-leg",
    "l-knee",
    "l-ankle",
):
    print(
        key,
        [round(sum(base[i][axis] for i in joints[key]) / len(joints[key]), 2) for axis in range(3)],
    )


def default_card(sex):
    white = [1.0, 1.0, 1.0, 1.0]
    dark = [0.27, 0.16, 0.13, 1.0] if sex else [0.15, 0.11, 0.10, 1.0]
    mid = [0.5] * 4
    eye = dict(
        whiteColor=white,
        pupilId=0,
        pupilColor=[0.34, 0.22, 0.17, 1.0] if sex else [0.23, 0.27, 0.26, 1.0],
        pupilW=0.59,
        pupilH=0.59,
        pupilEmission=0.0,
        blackId=0,
        blackColor=[0.04, 0.03, 0.02, 1.0],
        blackW=0.5,
        blackH=0.5,
    )
    face = dict(
        shapeValueFace=[0.5] * 59,
        headId=0,
        skinId=0,
        detailId=0,
        detailPower=0.5,
        eyebrowId=1 if sex else 8,
        eyebrowColor=dark,
        eyebrowLayout=mid,
        eyebrowTilt=0.5,
        eyelashesId=2 if sex else 0,
        eyelashesColor=dark,
        pupilSameSetting=True,
        pupilY=0.5,
        whiteShadowScale=0.5,
        pupil=[eye] * 2,
        hlId=0,
        hlColor=white,
        hlLayout=mid,
        hlTilt=0.5,
        moleId=0,
        moleColor=dark,
        moleLayout=mid,
        beardId=0,
        beardColor=dark,
        makeup=dict(
            cheekId=sex,
            cheekColor=[0.97, 0.45, 0.42, 0.36],
            lipId=sex,
            lipColor=[0.78, 0.32, 0.33, 0.54],
            eyeshadowId=0,
            eyeshadowColor=dark,
        ),
    )
    body = dict(
        shapeValueBody=[0.5] * 33,
        skinId=0,
        skinColor=[0.97, 0.855, 0.795, 1.0] if sex else [0.9, 0.75, 0.64, 1.0],
        detailId=0,
        detailPower=0.5,
        bustSoftness=0.5,
        bustWeight=0.5,
        nailColor=white,
        sunburnId=0,
        sunburnColor=white,
        nipId=0,
        nipColor=white,
        underhairId=0,
        underhairColor=dark,
    )
    hair = dict(
        sameSetting=True,
        autoSetting=False,
        parts=[
            dict(
                bundleId=(2 if sex else 5) if i == 0 else 0,
                id=(2 if sex else 5) if i == 0 else 0,
                baseColor=dark,
                topColor=dark,
                underColor=dark,
                specular=white,
                meshType=0,
                meshColor=dark,
                acsColorInfo=[],
                dictBundle={},
            )
            for i in range(4)
        ],
    )
    info = dict(
        baseColor=white,
        pattern=0,
        patternColor=white,
        layout=mid,
        rotation=0.0,
        glossPower=0.3,
        metallicPower=0.0,
    )
    clothes = dict(
        parts=[
            dict(
                id=(1 if sex else 3) if i in (0, 1) else int(i == 7),
                breakRate=0.0,
                colorInfo=[info] * 3,
                hideOpt=[False] * 2,
            )
            for i in range(8)
        ]
    )
    accessory = dict(
        parts=[
            dict(
                type=350,
                id=0,
                parentKey="N_Head",
                hideCategory=0,
                hideTiming=0,
                noShake=False,
                partsOfHead=True,
                addMove=[2, 3, [[0.0] * 3, [0.0] * 3, [1.0] * 3] * 2],
                colorInfo=[
                    dict(
                        color=white,
                        glossPower=0.5,
                        metallicPower=0.0,
                        smoothnessPower=0.5,
                    )
                ]
                * 4,
            )
        ]
        * 20
    )

    def wire(x):
        return msgpack.packb(x, use_single_float=True, use_bin_type=True)

    def length(b):
        return struct.pack("<I", len(b)) + b

    def text(s):
        return bytes([len(s.encode())]) + s.encode()

    blocks = {
        "Custom": b"".join(length(wire(a)) for a in [face, body, hair]),
        "Coordinate": length(wire(clothes)) + length(wire(accessory)),
        "Parameter": wire(
            dict(
                sex=sex,
                fullname="新角色",
                birthMonth=1,
                birthDay=1,
                futanari=False,
                personality=0,
                voiceRate=0.5,
            )
        ),
        "Parameter2": wire(dict(personality=0, voiceRate=0.5, trait=0, mind=0, hAttribute=0)),
    }
    info = []
    data = b""
    for k, b in blocks.items():
        info.append(dict(name=k, pos=len(data), size=len(b), version="1.0.0"))
        data += b
    # 由同一套内置模型离线渲染的头像。重建资源无需运行渲染器或安装 Direct3D。
    portrait = root / "scripts/assets/portraits" / ("female.png" if sex else "male.png")
    png = portrait.read_bytes()
    return (
        png
        + struct.pack("<I", 100)
        + text("【AIS_Chara】")
        + text("1.0.0")
        + bytes(4)
        + text("")
        + text("")
        + length(wire(dict(lstInfo=info)))
        + struct.pack("<Q", len(data))
        + data
    )


for sex, name in enumerate(["male", "female"]):
    (out / (name + ".png")).write_bytes(default_card(sex))
files = {
    n: hashlib.sha256((out / n).read_bytes()).hexdigest().upper() for n in ["male.png", "female.png", "character.hsm"]
}
files["classdata.tpk"] = hashlib.sha256((out.parent / "classdata.tpk").read_bytes()).hexdigest().upper()
(out / "manifest.json").write_text(
    json.dumps(dict(version=1, files=files), indent=2) + "\n",
    encoding="utf8",
    newline="\n",
)
