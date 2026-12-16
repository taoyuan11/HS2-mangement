# 捏人场景静帧对照

已缓存对照图时，按[独立预览拟合与回归](INDEPENDENT-FITTING.md)核对原卡和随卡资源的哈希，复用记录的相机直接开展离线回归。常规开发和验证无需再次启动游戏。

发布程序使用内置独立模型和随卡 MOD。只有采集参考画面时才需要游戏测试副本。采集工具强制使用 `-batchmode -silent-crashes`，通过离屏渲染获取参考图。采集失败时禁止切换到窗口模式。参考插件、用户卡片、游戏画面和用户 MOD 均不装入发布 ZIP。对照工具可直接读取独立角色包中的单张 PNG，不必把人物卡或游戏资源提前导入资料库。

批量检查时可先运行 `HS2MakerRender.exe <独立库> <角色包目录> <新输出目录> inspect-gpu`，核对每张卡的哈希、网格、部件可见性与缺失引用。此步骤没有实机参考，不能据此认定与游戏一致。执行下面的对照前，还需确认游戏测试副本已加载同版本的随卡 MOD，并记录额外插件、资源及报错。

## 复现

使用 Windows、PowerShell 7、Visual Studio 2022 Roslyn、Python 3.11 或更高版本以及 Pillow、NumPy、scikit-image。先执行 `scripts/package/Publish-Cpp.ps1 -PreviewTest`。下例使用已导入的独立库人物卡。直接检查下载包时可跳到“核对随卡 MOD”，用新路径自动[初始化独立库](../../docs/STANDALONE.md)。以下命令从仓库根目录运行，按本机情况设置变量。每次采集使用全新的输出目录和游戏副本，留足约 11 GiB 的副本空间。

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

## 核对随卡 MOD

角色包根目录应同时包含人物卡和 `mods` 子目录。将上例中的 `$parameters.Card` 改为包内 PNG 的实际路径，指定新目录并运行以下命令。独立库可以为空，独立端只用卡片、随卡素材、内置模型和相机参数。

```powershell
$folder = 'D:\Cards\Example'
$parameters.Card = "$folder\UserData\chara\female\Example.png"
$test = 'D:\HS2Tests\Case02'
& .\tests\unity\Invoke-MakerReference.ps1 @parameters -CardPackage $folder -Sandbox "$test\player" -Output "$test\game"
& "$package\HS2MakerRender.exe" $library $parameters.Card "$test\preview" "$test\game\fixture.json"
python tests/unity/Compare-Maker.py "$test\game" "$test\preview" --card-package $folder
```

实机副本只从角色包复制 `mods` 中的 zipmod，插件使用对照环境中已安装的版本。此模式不记录骨骼变换。对照脚本把文件相对路径、SHA-256 及插件清单写入 `package.json`。评分时复核原卡、zipmod 清单、内容哈希和 Sideloader 加载数量。仅有 `mods.json` 的历史采集不能作内容哈希验证。加载数齐全也无法排除缺失的资源引用或插件报错，仍须查看 `unity.log`。

## 口径

- 校验 PNG 的 SHA-256、分辨率、动作、采样时刻、镜头与机位。另行校验 `scope.json` 的实际动作名，允许独立骨架用 `idle` 对应游戏的 `Idle_00`。相机坐标允许单精度序列化误差 0.00001。禁止在评分前平移、配准或缩放图像。
- 固定 35° 视场角、30 Hz、待机动画第 0 帧、睁眼与着装，预热后每个机位积累 48 帧。实机与原生渲染器分别输出人物画面和对应空背景。内置基础模型没有时间累积，直接输出单帧。
- 复用 `Compare-UnityVisual.py`。任一通道和对应空背景相差超过 4 色阶即纳入前景，取两端前景并集。对原图计算 7×7 RGB SSIM。脸部项包括该近景的整个可见人物。每个视角单独要求 SSIM ≥ 0.99 且平均通道绝对误差 ≤ 2/255。失败返回非零状态。
- `metrics.json` 记录原图、空背景的哈希及逐项结果。差异图仅展示前景，逐通道放大 4 倍。

## 2026-12-13 独立库检查

空库直接打开下载目录中的 79 张人物卡，识别 1,013 个随卡 zipmod。四个机位共 316 次 GPU 检查均有非空前景，全部近景检出头部和眼睛。23 张卡报告缺失资源包或 MOD 条目，13 条不同的资源包路径在全部随卡 zipmod 中均未找到。这项检查不涉及游戏图像。

| 对照来源 | 视角 | 平均 SSIM | 平均通道绝对误差（0–255） | 达标 |
|---|---:|---:|---:|---:|
| 本次实机，4 张卡，1080p | 16 | 0.5494 | 26.71 | 0/16 |
| 既有实机图，16 张卡，720p | 64 | 0.4338 | 30.39 | 0/64 |

1080p 四张卡均在 720p 样本内。新采集核对了原卡、随卡 zipmod 的 SHA-256 和实机加载数，四组机位最大偏差均为零。历史采集只校验了人物卡哈希、MOD 相对路径和加载数量。

| 1080p 实机样本 | 随卡 MOD | 正面 SSIM | 侧面 | 背面 | 脸部 |
|---|---:|---:|---:|---:|---:|
| 佐娅 · 能天使 | 14 | 0.6781 | 0.6375 | 0.6333 | 0.4628 |
| 零 · 新生 | 10 | 0.5241 | 0.3735 | 0.4043 | 0.4199 |
| 潜伏者 · 灵契魂结 | 11 | 0.5730 | 0.5606 | 0.5072 | 0.6295 |
| 比安卡 · 晖暮 | 17 | 0.6301 | 0.6663 | 0.6173 | 0.4725 |

游戏日志有配饰界面、发饰颜色和湿润效果相关的空引用异常，可能影响参考画面。两组均未达到画面一致性要求。与修改前的同一组 720p 参考图相比，平均 SSIM 从 0.4329 升至 0.4338，64 个视角中 27 个下降。背面平均通道误差从 31.35 降至 30.99，脸部则从 33.51 升至 34.15。主要可见差异包括眼睑与下颌、发束覆盖、手套和肩带的穿插、裙摆姿态及材质反光。

## 2026-12-12 历史记录

下表只适用于当时的两张卡和对应的渲染环境。当前独立模型、骨架及着色器已更换，这些数值不能用于评估独立预览。对当前版本请按上面的步骤重新测量。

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
