"""用路径和文本对象替身验证导入脚本的路径解析，测试机无需安装 Blender。"""

import runpy
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

IMPORTER = Path(__file__).resolve().parents[2] / "src/HS2Manager.NativeExport/Resources/ModelExport/BlenderImport.py"


class ImportPaths(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name).resolve()
        self.folder = self.root / "角色 包"
        self.folder.mkdir()
        self.text = SimpleNamespace(filepath=str(self.folder / "Blender导入.py"))
        self.space = SimpleNamespace(text=self.text)
        bpy = SimpleNamespace(
            context=SimpleNamespace(space_data=self.space), path=SimpleNamespace(abspath=self.absolute)
        )
        with patch.dict(sys.modules, {"bpy": bpy}):
            module = runpy.run_path(str(IMPORTER))
        self.directory = module["package_directory"]
        self.resolve = module["package_path"]

    def absolute(self, path):
        return str(self.root / path[2:]) if path.startswith("//") else path

    def test_text_paths(self):
        with patch.object(sys, "argv", ["background"]):
            self.assertEqual(self.directory(), self.folder)
            self.text.filepath = "//角色 包/Blender导入.py"
            self.assertEqual(self.directory(), self.folder)
            self.text.filepath = ""
            with self.assertRaisesRegex(ValueError, "文本 → 打开"):
                self.directory()
            self.space.text = None
            self.assertEqual(self.directory(), IMPORTER.parent)

    def test_command_line_takes_priority(self):
        with patch.object(sys, "argv", ["background", "--", str(self.root)]):
            self.assertEqual(self.directory(), self.root)

    def test_package_boundary(self):
        (self.folder / "materials.json").write_text("{}", encoding="utf-8")
        self.assertEqual(self.resolve(self.folder, "materials.json"), self.folder / "materials.json")
        with self.assertRaisesRegex(ValueError, "角色文件夹之外"):
            self.resolve(self.folder, "../character.fbx")
        with self.assertRaisesRegex(ValueError, "missing.fbx"):
            self.resolve(self.folder, "missing.fbx")


if __name__ == "__main__":
    unittest.main()
