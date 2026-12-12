"""编译 CC0 模型、标记点和形变，开发时运行。正式版直接读取版本库内的产物。"""

from pathlib import Path
from urllib.request import urlopen
import hashlib, json, io, struct, zipfile, re, posixpath
from PIL import Image, ImageDraw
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
        "https://api.github.com/repos/makehumancommunity/makehuman/git/trees/"
        + commit
        + "?recursive=1",
    )
)
assert tree["sha"] == commit
paths = {
    Path(e["path"]).stem: e
    for e in tree["tree"]
    if e["path"].endswith((".target", "/base.obj"))
}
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
assert (
    hashlib.sha256(archive).hexdigest()
    == "b542127a8e25547c7c29c19f2d1d2adb9a664c80396ecd694095dbc8028a0107"
)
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
            f = [
                tuple(int(n or "1") - 1 for n in (v + "//").split("/")[:2])
                for v in row[1:]
            ]
            for i in range(1, len(f) - 1):
                groups.setdefault(name, []).append([f[0], f[i], f[i + 1]])
    return points, uv, groups


base, uv, groups = obj(fetch("base"))
joints = {
    name[6:]: sorted({v[0] for f in faces for v in f})
    for name, faces in groups.items()
    if name.startswith("joint-")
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


parts = {}
for name in [
    "hair/bob02",
    "hair/short01",
    "hair/long01",
    "hair/ponytail01",
    "clothes/male_casualsuit03",
    "clothes/female_casualsuit01",
    "clothes/female_casualsuit02",
    "clothes/male_casualsuit02",
    "clothes/shoes04",
    "clothes/fedora01",
    "eyebrows/eyebrow001",
    "eyelashes/eyelashes01",
    "eyes/low-poly",
]:
    source = next(
        n for n in z.namelist() if n.startswith(name + "/") and n.endswith(".mhclo")
    )
    content = z.read(source).decode()
    assert "CC0" in content

    def rel(k):
        return posixpath.normpath(
            name + "/" + re.search("^" + k + r"\s+(\S+)", content, re.M)[1]
        )

    points, tex, faces = obj(z.read(rel("obj_file")).decode().splitlines())
    triangles = [f for group in faces.values() for f in group]
    data = mesh(tex, triangles)
    uvs = tex
    links = []
    for row in (
        re.split(r"\nverts[^\n]*\n", content)[1].split("delete_verts")[0].splitlines()
    ):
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
    data["texture"] = texture(
        posixpath.normpath(posixpath.dirname(mat) + "/" + tex), 256
    )
    removed = set()
    if "delete_verts" in content:
        for a, b in re.findall(
            r"(\d+)(?:\s*-\s*(\d+))?", content.split("delete_verts")[1]
        ):
            removed.update(range(int(a), int(b or a) + 1))
    data["hide"] = sorted(removed)
    key = name.split("/")[-1]
    if "casualsuit" in key:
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
            assert part["indices"]
            part["texture"] = data["texture"]
            part["links"] = data["links"]
            part["hide"] = [i for i in sorted(removed) if int(base[i][1] < 0.9) == slot]
            parts[key + "_" + str(slot)] = part
    else:
        parts[key] = data

for name, upper in [("head", True), ("body", False)]:
    parts[name] = mesh(
        uv,
        [
            f
            for f in groups["body"]
            if (sum(base[v[0]][1] for v in f) / 3 > 5.85) == upper
        ],
    )
raw = {
    "version": 1,
    "joints": joints,
    "base": pack("3f", base),
    "shapes": shapes,
    "parts": parts,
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
    draw = ImageDraw.Draw(image)
    # 在躯干与大腿上部烘焙深色内搭，可单独切换外层服装。
    for f in groups["body"]:
        x, y = [sum(base[v[0]][k] for v in f) / 3 for k in (0, 1)]
        if -1.65 < y < 5.05 and abs(x) < 2.03:
            polygon = [
                (round(uv[t][0] * 1023), round((1 - uv[t][1]) * 1023)) for i, t in f
            ]
            draw.polygon(polygon, fill=(47, 56, 70), outline=(47, 56, 70), width=2)
    raw[sex] = image.tobytes()


def save(name, obj):
    (out / name).write_bytes(
        msgpack.packb(obj, use_bin_type=True, use_single_float=True)
    )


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
        [
            round(sum(base[i][axis] for i in joints[key]) / len(joints[key]), 2)
            for axis in range(3)
        ],
    )


def default_card(sex):
    white = [1.0, 1.0, 1.0, 1.0]
    dark = [0.29, 0.18, 0.15, 1.0]
    mid = [0.5] * 4
    eye = dict(
        whiteColor=white,
        pupilId=0,
        pupilColor=[0.75, 0.5, 0.35, 1.0],
        pupilW=0.5,
        pupilH=0.5,
        pupilEmission=0.0,
        blackId=0,
        blackColor=dark,
        blackW=0.5,
        blackH=0.5,
    )
    face = dict(
        shapeValueFace=[0.5] * 59,
        headId=0,
        skinId=0,
        detailId=0,
        detailPower=0.5,
        eyebrowId=0,
        eyebrowColor=dark,
        eyebrowLayout=mid,
        eyebrowTilt=0.5,
        eyelashesId=0,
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
            cheekId=0,
            cheekColor=white,
            lipId=0,
            lipColor=white,
            eyeshadowId=0,
            eyeshadowColor=dark,
        ),
    )
    body = dict(
        shapeValueBody=[0.5] * 33,
        skinId=0,
        skinColor=white,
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
                bundleId=sex if i == 0 else 0,
                id=sex if i == 0 else 0,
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
                id=int(i in (0, 1, 7)),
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
        "Parameter2": wire(
            dict(personality=0, voiceRate=0.5, trait=0, mind=0, hAttribute=0)
        ),
    }
    info = []
    data = b""
    for k, b in blocks.items():
        info.append(dict(name=k, pos=len(data), size=len(b), version="1.0.0"))
        data += b
    png = (root / "src/HS2Manager.NativeApp/Assets/Brand/hs2-manager.png").read_bytes()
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
    n: hashlib.sha256((out / n).read_bytes()).hexdigest().upper()
    for n in ["male.png", "female.png", "character.hsm"]
}
(out / "manifest.json").write_text(
    json.dumps(dict(version=1, files=files), indent=2) + "\n",
    encoding="utf8",
    newline="\n",
)
