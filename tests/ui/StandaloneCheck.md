# 无界面验证 Windows 便携包

在 Windows x64 上运行。使用本次源码构建的 `hs2_ui_fixtures.exe`，不运行 ZIP 内的应用或更新器。若单独分发验证工具，将 `Test-StandaloneZip.ps1`、`Test-StandaloneLibrary.ps1` 和 `hs2_ui_fixtures.exe` 放在同一目录。

```powershell
$build = Join-Path $env:LOCALAPPDATA 'HS2Manager/CppBuild/check'
.\scripts\build\Build-Cpp.ps1 -SkipUi -BuildDirectory $build
.\tests\ui\Test-StandaloneZip.ps1 -Archive '<便携 ZIP 路径>' -SHA256 '<交付清单中的 SHA-256>' `
    -FixtureTool "$build/modules/Release/hs2_ui_fixtures.exe" -Output '<尚不存在的结果目录>'
```

脚本校验 ZIP、资源清单和包内文件，检查是否夹带游戏数据。控制台工具在临时目录创建独立资料库，分别检查初次扫描、已有库重开、80 张人物卡和 1 张普通图片的分类，以及普通图片导入。它会将内置男女卡分别导入新库，修改脸部滑杆，另存后用新进程回读，并核对原件哈希。工具退出后删除本轮临时资料库。

附加样本可用 `-AdditionalCards @('D:\Cards\male.png','D:\Cards\female.png')`。只复制指定 PNG，不加载同目录的配套素材。每张卡都在不同的临时资料库中验证。

结果目录保留解压文件、`run.json`、`package-files.csv` 和 `library.log`。内置样本的校验记录为 `evidence/roundtrip.json` 和 `evidence/male.json`，附加样本为 `evidence/sample-N.json`。

此检查不验证窗口显示、交互、进程 I/O 或系统路径访问。`Read-StandaloneFileTrace.ps1` 仅供分析已有的旧版窗口测试记录。
