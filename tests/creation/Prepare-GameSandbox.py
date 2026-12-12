"""在独立游戏副本中准备创作工程验收依赖。"""

import argparse
import hashlib
import json
import os
import pathlib
import shutil

PURPOSE = "hs2-creation-game-validation"


def native_path(path):
    """兼容超过 Windows MAX_PATH 的游戏依赖目录。"""
    resolved = str(pathlib.Path(path).resolve())
    if os.name == "nt" and not resolved.startswith("\\\\?\\"):
        resolved = "\\\\?\\UNC\\" + resolved[2:] if resolved.startswith("\\\\") else "\\\\?\\" + resolved
    return pathlib.Path(resolved)


def prepare_sandbox(sandbox, game):
    marker = sandbox / "creation-sandbox.json"
    if marker.is_file():
        metadata = json.loads(marker.read_text(encoding="utf-8"))
        if metadata.get("purpose") != PURPOSE or not (sandbox / "HoneySelect2.exe").is_file():
            raise ValueError("验收副本标记无效或缺少游戏程序")
        source = native_path(metadata["source"])
        if game and native_path(game) != source:
            raise ValueError("不能混用不同来源的游戏副本")
    elif game:
        source = native_path(game)
    else:
        raise ValueError("首次创建验收副本需要 --game")
    if sandbox.is_relative_to(source) or source.is_relative_to(sandbox):
        raise ValueError("游戏与验收目录不能重叠")
    if marker.is_file():
        return
    if not (source / "HoneySelect2.exe").is_file():
        raise ValueError("游戏目录缺少 HoneySelect2.exe")

    # 仅在新目录创建副本。复制完成前不写入标记，避免验收使用不完整的副本。
    sandbox.mkdir(parents=True, exist_ok=False)
    directories = [
        "HoneySelect2_Data",
        "MonoBleedingEdge",
        "DefaultData",
        "BepInEx/core",
        "BepInEx/plugins/HS2_BepisPlugins",
    ]
    directories += [
        "abdata/" + name
        for name in ("chara", "list", "gamedata", "title", "etcetra", "animator", "custom", "prefabs", "lut")
    ]
    for directory in directories:
        if (source / directory).is_dir():
            shutil.copytree(source / directory, sandbox / directory)
    for name in ("HoneySelect2.exe", "UnityPlayer.dll", "UnityCrashHandler64.exe", "winhttp.dll", "doorstop_config.ini"):
        shutil.copy2(source / name, sandbox / name)
    for path in (source / "abdata").iterdir():
        if path.is_file() and not path.suffix:
            shutil.copy2(path, sandbox / "abdata" / path.name)
    for directory in ("plugins", "patchers", "config"):
        (sandbox / "BepInEx" / directory).mkdir(parents=True, exist_ok=True)
    (sandbox / "BepInEx/config/BepInEx.cfg").write_text(
        "[Caching]\nEnableAssemblyCache = false\n\n"
        "[Preloader.Entrypoint]\nAssembly = UnityEngine.CoreModule.dll\nType = Application\nMethod = .cctor\n\n"
        "[Logging.Disk]\nWriteUnityLog = true\n",
        encoding="utf-8",
    )
    marker.write_text(json.dumps({"source": str(source), "purpose": PURPOSE}), encoding="utf-8")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--game", help="首次创建副本时指定游戏目录")
    parser.add_argument("--sandbox", required=True)
    parser.add_argument("--report", required=True)
    args = parser.parse_args()
    sandbox = native_path(args.sandbox)
    report = json.loads(native_path(args.report).read_text(encoding="utf-8"))
    prepare_sandbox(sandbox, args.game)
    copied = []
    for case in report["cases"]:
        generated = case["guid"].lower() + ".zipmod"
        for folder in case["packages"]:
            package = native_path(folder)
            for path in package.rglob("*"):
                relative = path.relative_to(package)
                if not path.is_file() or relative.parts[0] not in ("mods", "BepInEx", "abdata"):
                    continue
                # 工程素材由安装验收程序写入并登记回退日志。
                if path.name.lower() == generated:
                    continue
                target = sandbox / relative
                if not native_path(target).is_relative_to(sandbox):
                    raise ValueError("Sandbox destination escapes through a link")
                target.parent.mkdir(parents=True, exist_ok=True)
                if (
                    not target.exists()
                    or hashlib.sha256(path.read_bytes()).digest() != hashlib.sha256(target.read_bytes()).digest()
                ):
                    shutil.copy2(path, target)
                    copied.append(str(relative))
    print(json.dumps({"copied_dependencies": copied}, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
