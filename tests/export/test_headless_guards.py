"""用空的编辑器接口验证测试脚本在访问场景前拒绝窗口模式。"""

import runpy
import sys
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

FOLDER = Path(__file__).resolve().parent


class HeadlessGuards(unittest.TestCase):
    def test_blender_requires_background(self):
        modules = {
            "bpy": SimpleNamespace(app=SimpleNamespace(background=False)),
            "mathutils": SimpleNamespace(Vector=None),
            "mathutils.kdtree": SimpleNamespace(KDTree=None),
            "numpy": SimpleNamespace(),
        }
        scripts = (
            "Compare-NativeEnvironment.py",
            "Test-BlenderExport.py",
            "Test-BlenderPackedScene.py",
            "Test-NativeBlenderScene.py",
            "Test-NativeUnrealGeometry.py",
        )
        with patch.dict(sys.modules, modules), patch.object(sys, "dont_write_bytecode", True):
            for name in scripts:
                with self.subTest(name=name), self.assertRaisesRegex(RuntimeError, "--background"):
                    runpy.run_path(str(FOLDER / name))

    def test_unreal_requires_all_headless_flags(self):
        scripts = {
            "Test-UnrealExport.py": "-run=pythonscript",
            "Test-UnrealRender.py": "-RenderOffscreen",
            "Test-NativeUnrealScene.py": "-RenderOffscreen",
        }
        for name, mode in scripts.items():
            flags = [mode, "-Unattended", "-NoSplash"]
            for missing in flags:
                command = " ".join(flag for flag in flags if flag != missing)
                system = SimpleNamespace(get_command_line=lambda line=command: line)
                with (
                    self.subTest(name=name, missing=missing),
                    patch.dict(sys.modules, {"unreal": SimpleNamespace(SystemLibrary=system)}),
                ):
                    with self.assertRaisesRegex(RuntimeError, "-Unattended"):
                        runpy.run_path(str(FOLDER / name))
