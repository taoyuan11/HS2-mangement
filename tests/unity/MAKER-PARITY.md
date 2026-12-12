# 捏人场景静帧对照

在本机测试副本里实测。发布程序只需要独立库和导入的资源。实机插件、角色卡、游戏画面、导入目录均不装入 ZIP。

## 复现

使用 Windows、PowerShell 7、Visual Studio 2022 Roslyn、Python 3.11 或更高版本以及 Pillow、NumPy、scikit-image。先执行 `scripts/package/Publish-Cpp.ps1 -PreviewTest`，再按[独立资源库说明](../../docs/STANDALONE.md)初始化库并导入。以下命令从仓库根目录运行，按本机情况设置变量。每次采集使用全新的输出目录和游戏副本，留足约 11 GiB 的副本空间。

```powershell
$game = 'D:\Games\HS2'
$package = 'D:\HS2Manager'
$library = "$package\Data\Library"
$card = "$library\UserData\chara\female\HS2_ill_F_000.png"
$compiler = 'C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\Roslyn\csc.exe'
$runner = "$buildDirectory\modules\src\HS2Manager.NativeCreation\Release\hs2_creation_tool_runner.exe"
$test = 'D:\HS2Tests\Case01'
$parameters = @{
    Game = $game
    Card = $card
    Runner = $runner
    Compiler = $compiler
    Height = 2160
}
& .\tests\unity\Invoke-MakerReference.ps1 @parameters -Sandbox "$test\player" -Output "$test\game"
& "$package\HS2MakerRender.exe" $library $card "$test\preview" "$test\game\fixture.json"
python tests/unity/Compare-Maker.py "$test\game" "$test\preview"
```

`$buildDirectory` 是 Build-Cpp 输出中 `bin` 和 `modules` 的上级目录。实机端使用基础游戏、Bepis、HS2API、XUnity.ResourceRedirector、GravityAdjust、DHH、BetterAA 和本机环境设置。副本内的插件仅在存在专用标记和测试环境变量时运行。完成采集后确认程序退出，再清理专用副本。保留输出目录。检查 `environment.txt` 中的 CharaCustom、DHH 加载状态和 CTAA。

还可以先在离线端自动取景，再用实机复核。此时离线工具没有接触任何参考图或游戏相机文件。

```powershell
& "$package\HS2MakerRender.exe" $library $card "$test\automatic" 2160
& .\tests\unity\Invoke-MakerReference.ps1 @parameters -Sandbox "$test\second-player" -Output "$test\second-game" -Cameras "$test\automatic\fixture.json"
python tests/unity/Compare-Maker.py "$test\second-game" "$test\automatic"
```

## 口径

- 校验 PNG 的 SHA-256、分辨率、动作、镜头与机位。相机坐标允许单精度序列化误差 0.00001。禁止在评分前平移、配准或缩放图像。
- 固定 35° 视场角、30 Hz、待机动画第 0 帧、睁眼与着装，预热后每个机位积累 48 帧。实机与原生渲染器分别输出人物画面和对应空背景。内置基础模型没有时间累积，直接输出单帧。
- 复用 `Compare-UnityVisual.py`。任一通道和对应空背景相差超过 4 色阶即纳入前景，取两端前景并集。对原图计算 7×7 RGB SSIM。脸部项包括该近景的整个可见人物。每个视角单独要求 SSIM ≥ 0.99 且平均通道绝对误差 ≤ 2/255。失败返回非零状态。
- `metrics.json` 记录原图、空背景的哈希及逐项结果。差异图仅展示前景，逐通道放大 4 倍。

## 2026-12-12 本机实测

| 4K 游戏确定机位 | 正面 | 侧面 | 背面 | 脸部 |
|---|---:|---:|---:|---:|
| 女卡 000 内置模型 | 49.22% | 37.59% | 41.66% | 34.93% |
| 女卡 000 导入后 | 99.13% | 99.34% | 99.44% | 99.21% |
| 男卡 000 内置模型 | 40.71% | 25.96% | 32.07% | 42.40% |
| 男卡 000 导入后 | 99.50% | 99.09% | 99.63% | 99.38% |

4K 固定机位下 8 项平均 SSIM 为 99.34%，最大平均通道误差为 1.109/255。反向测试由预览确定机位，8 项最低为 99.07%。男卡两个渲染器各自取景时，侧面发生约 0.28 像素的横向偏移。因此该组只在两端使用同一机位时计入验收。

720p 和 1080p 各通过 7 项，女卡脸部为 98.37% 和 98.69%，差异主要在发丝。女卡还存在 TranslationHelper、Colliders 和 ABM 扩展数据格式提示。本结果不外推到完整插件包、其他卡、视频、交互窗口或不同显卡。

- 女卡 SHA-256 `326D29B6D415F406D5F94FB5CD7FFE8D27ACC340261BB2E45DA4C2D17B7B1448`
- 男卡 SHA-256 `E9FD8030FCDE05FDEB849560281111295EABBC033D8DE48D9DEB2AC9DCB9CBB8`
