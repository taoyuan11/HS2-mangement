# 独立资源库

首次运行直接打开资料库。程序从自身目录的 `Resources/Standalone` 读取内置模型、两张人物卡和版本清单，启动和打包时校验 SHA-256。资源不完整时，从同一版本的完整发布包重新解压该目录。用户文件单独保存在数据目录中。

## 怎样打开有配套 MOD 的人物卡

1. **查看整个下载目录**。点击搜索栏下方的“预览文件夹”，选包含多个角色包的上层文件夹，也可直接拖到临时预览区。左侧列表可切换有效人物卡。普通图片、失效卡、安装目录、链接和插件 DLL 会跳过。
2. **查看单张 PNG 或压缩包**。点击“临时预览”，打开原来的 PNG、ZIP、7Z 或 RAR。单张 PNG 遵循下方的角色包结构时会自动找到同一包里的素材。加密压缩包可在界面中输入密码。
3. **补充缺件**。展开预览中的“素材诊断与替代明细”，按问题槽位核对 GUID、清单编号、模型和贴图来源。点击“补充素材”，可多选 .zipmod、.zip 或 .unity3d，也支持不含人物卡的普通 ZIP、7Z、RAR 素材合集。补充用的压缩包如需密码，应先解压。若合集含有角色卡，请按上一步直接预览并选择角色。清单命中后如果还缺模型包，可继续补充对应的 UnityFS 文件。逻辑路径相同、内容不同的包不能同时绑定给同一张卡。
4. **保存临时预览**。临时补充与替代发型选择在关闭后失效。点击“将此卡与当前素材导入资料库”，复制当前卡、选定版本的配套素材及发型选择。此操作不改变压缩包或 PNG。资料库中使用“补充素材”和“替代发型”时，选择会直接保存在当前卡的记录中。
5. **直接导入**。点击“导入 PNG”选择人物卡，或者将已解压的角色文件夹拖到资料库区域。程序自动匹配并保存兼容的配套素材，相同文件只存一份。多个包共用素材时，拖入包含共享 `mods` 的上层目录。角色自己的 MOD 优先于共享版本。完成后可核对配套数量和警告，移走下载目录后仍可使用已保存的素材。

```text
下载目录/
  角色甲/
    UserData/chara/female/甲.png
    mods/甲的发型.zipmod
    mods/甲的服装.zipmod
  角色乙/
    UserData/chara/male/乙.png
    mods/乙的服装.zipmod
```

临时预览不安装素材。单张卡的 `UserData` 与 `mods` 应放在同一层，也支持 `角色甲/甲.png` 和 `角色甲/mods/` 并排存放。预览或导入时只选 `UserData`、`chara`、`female`、`male` 或下级分类目录也能找到同包的 `mods`，只处理所选目录下的人物卡。

没有 `mods` 文件夹时，单选 PNG 也会匹配同一目录里由这张卡明确引用的 `.zipmod`。有 `mods` 文件夹时，带兼容清单的 `.zip` 也可使用。MOD 清单引用的模型或贴图缺包时，程序会从随包的 `.unity3d` 文件中匹配能确定来源的 UnityFS 资源。无关的散包会跳过，同一层有多份内容不同的候选时保留警告，可通过“补充素材”手动指定。程序不执行包内插件 DLL。

打开多个包的上层目录时，程序按目录关系区分角色专用和共享素材。已有配套素材的卡单独建立索引，避免同名 MOD 串用。切换角色后，上一张卡的临时解包文件会在预览或导出用完时释放。裸卡可从独立库的 `mods` 匹配素材。PNG 通常只含参数、封面和部分贴图，单独复制 PNG 可能丢失原来的网格、发型或服装。

## 数据位置与升级

- 默认库为 `Data/Library`。指定 `--data` 时随数据目录创建。数据库、操作日志、工程和封面留在数据目录中。可在设置里更换独立库。备份时请同时保留数据目录和独立库。
- 人物卡保存在 `UserData/chara/male` 和 `UserData/chara/female`。随卡导入的 MOD 和索引位于 `Assets/CardMods`，请一起备份。移动或重命名库内的卡不会改变原始 PNG。编辑后另存、覆盖及恢复备份时会保留配套文件关联，另存的卡与原卡共用已导入的 MOD。单独把新 PNG 复制到另一台电脑仍需要带上配套素材。
- 升级后不自动读取旧游戏目录的素材，也不会继续从该目录复制文件。旧记录保留，原件不动。若默认库会落在旧游戏目录内，改用 `%LOCALAPPDATA%\HS2Manager\Libraries\<数据目录标识>`。要在新库中使用已有的独立角色包，请按上文导入。
- 独立库之间可以迁移卡片和随卡素材。复制时校验 SHA-256，取消后可刷新继续。遇到同名冲突先在库外备份并处理。请选择互不包含的目录，预留足够的磁盘空间。作品安装及回退只对当前库生效。
- 应用使用随程序提供的独立场景。以前导入的 `Assets/Maker` 不参与独立预览或迁移，原文件保留。发布包无需游戏安装、原版资源导入工具、Unity 或游戏插件环境。

## 预览和兼容范围

- 内置成年男女基础体型、发型、服饰、眉形和睫毛。独立骨架支持多关节蒙皮、待机、眨眼、环顾、招手和基准站姿。按卡片的体型、肤色、瞳色、妆容及可识别的 ABMX 参数进行形变。部分缺失的耳饰可用独立耳环代替，保留左右和偏移。服饰按肩、肘、膝、鞋跟和脚踝等部位适配，支持按双腿的实际衣片范围遮挡内层织物。
- 从随卡 MOD 读取可识别的网格、子材质、颜色分区、法线、遮蔽和光泽贴图，支持 BC1、BC3、BC4、BC5 和 BC7 压缩纹理。使用实时阴影、环境遮蔽、抗锯齿和独立背景。无兼容硬件设备时尝试 Windows 自带的 D3D11 软件渲染，速度可能较慢。
- 资源缺失时按部件回退。预览说明列出未解析的引用，原卡中的编号保留。部分缺失的发型、裙装或鞋靴可根据现有参数生成近似外形。整套衣服缺失时，程序会尝试从卡片封面提取配色。若能辨认简单背景和双臂平举的轮廓，还会估算裙宽和袖口尺寸。对于肩饰明显、头顶被裁掉且原卡引用的顶饰缺失的套装，程序可能用双弧发簪代替顶饰。内置素材无法还原缺失的原始模型。
- 部分发束缺失时会补齐发根。同一后发的发丝、发根内衬和发饰共用主发束的高度调整。发型整体缺失时，独立发型根据发根、发梢配色和分束设置生成，单束后发可读取卡片中的收束位置和转角。缺失模型无法仅由编号还原。
- 单独缺失前发时，若没有配饰刘海或已生成的完整发型，程序根据分缝和发色补上独立发束。手套根据两只手各自的指尖、指根和掌心覆盖情况遮挡手部，露指和透明部分保留皮肤。网格稀疏或手指姿态差异大时仍可能穿插。
- 多个衣片共用图集时，程序根据材质编号匹配染色遮罩。分区金属度保留高于 1 的设置，遮蔽贴图单独参与环境光计算。布料、金属和眼睛的高光由独立着色器计算。
- 第三方插件逻辑、原版基础脸型和骨架、皮肤与面部 UV、物理、光照和自定义着色器仍会造成外观差异。资料库能打开一张卡或依赖检查通过，均不代表画面与游戏一致。
- 人物卡、zipmod 和 FBX 可导出。FBX 使用独立骨架和贴图。生成 Blender、Unreal 原生项目仍需对应软件。独立材质与组件模板供本地构建、预览和回读，不保证游戏内加载或材质效果。

## 离线导出对照图

在发布目录指定独立库、人物卡或角色包，以及尚不存在的输出目录。首次运行可以直接指定新路径或空目录，工具会校验内置资源并初始化独立库。也可以指定已有独立库。不要把角色包目录、游戏或 Studio 安装目录当作独立库。默认按 3840×2160 渲染，最后一个参数可选 `720`、`1080` 或 `2160`。

```powershell
.\HS2MakerRender.exe ".\Data\Library" "D:\Cards\example.png" ".\Views" 2160
.\HS2MakerRender.exe ".\Data\Library" "D:\Cards\example.zip" ".\PackageViews" 1080
.\HS2MakerRender.exe ".\Data\Library" "D:\Cards" ".\FolderViews" 720
.\HS2MakerRender.exe ".\Data\Library" "D:\Cards" ".\Geometry" inspect
.\HS2MakerRender.exe ".\Data\Library" "D:\Cards" ".\Coverage" inspect-gpu
```

文件夹和压缩包沿用界面的临时预览流程。每张卡分别输出到 `card-1`、`card-2` 等目录，`archive.json` 列出相对路径、卡片校验值、包内 MOD 数量和警告。需要密码的压缩包请使用界面打开。`inspect` 只记录网格、边界和诊断，可用于大批量检查。

`inspect-gpu` 还会在 Direct3D 11 上按正面、侧面、背面和面部的自动取景检查部件可见性。输出 `geometry.json` 中的 `coverage.views` 按部件统计像素，`mixed` 为边界和半透明混合区域。检查时按部件编号着色，不生成预览图片。遮挡、眨眼、面具会影响计数，结果不能代替彩色画面对照。

批量检查解压后的角色文件夹时，可用 Python 3.11 或更高版本从源码目录运行下列命令。第二个目录是上一步 `inspect-gpu` 生成的目录。已知有效卡数时填写 `--expect`，否则可省略。

```powershell
python tests/unity/Check-StandaloneCoverage.py "D:\Cards" "D:\Coverage" --expect 79
```

脚本核对每张原卡的 SHA-256、独立场景标记、网格、包围盒和四个视角的前景。少卡、空帧或哈希错误时返回非零状态。`review` 分别列出找不到的 MOD、资源包或条目（`unresolved`）、没有匹配模型的服装和配饰（`unmatchedModels`）以及未检出的部件（`invisible`）。同一张卡可能同时出现多类问题。近景找不到眼睛时可先看面具和刘海，正面找不到衣物时还要检查服装是否做成了配饰。模型缺失时生成的替代外观也会产生前景像素，外观还需按[实机对照说明](../tests/unity/MAKER-PARITY.md)核验。

工具根据实际参与绘制的网格和头部位置计算机位，输出 `front.png`、`side.png`、`back.png`、`face.png`、对应空背景、相机与诊断记录。复现取景时，可把最后一个参数换为同一张卡的 `fixture.json`。复用前会核对卡片 SHA-256。可在配置中指定 `Motion`（`idle`、`look`、`wave`、`mannequin`）、`Time`（秒）及 `Software`（是否使用软件渲染）。窗口尺寸、交互、动画和灯光都可能改变画面。

### 复用多张卡的对照机位

已保存对照机位时，可把多张卡放进同一份 UTF-8 JSON 计划。每条记录使用 PNG 和对应的 `fixture.json`。打开一张卡时只查找该卡及其配套素材。相机参数沿用该卡的记录。独立模型、着色器和背景由程序自身提供。

```json
{
  "parts": true,
  "cases": [
    {"card": "D:/Cards/A/character.png", "fixture": "D:/Comparison/A/fixture.json"},
    {"card": "D:/Cards/B/character.png", "fixture": "D:/Comparison/B/fixture.json"}
  ]
}
```

```powershell
.\HS2MakerRender.exe ".\Data\Library" --batch ".\BatchViews" ".\plan.json"
```

输出按人物卡 SHA-256 分目录，卡片重复、机位与卡片不匹配或输出目录已存在时会报错。启用 `parts` 时，每个视角另存一张部件分区图供诊断。普通的窗口预览和单卡导出无需对照机位、截图或测试程序。

### 预览差异

体型修正作用于绑定姿势下的顶点、法线和切线。服装和身体共享躯干、肩袖和腿部轮廓调整。发型槽和配饰槽中的发束根据各自的挂点附着到头部。缺少实际的发型模型时，程序可以生成近似的发束，仍保留原资源缺失记录。缺少底图时，随卡法线和独立生成的发丝遮罩可帮助表现发梢。预览有内容、部件齐全、画面与对照一致是三项不同的检查。

## 开发与验证

批量参数测试、轮廓和材质误差测量、未参与拟合的素材分组及验收规则见[独立预览拟合与回归](../tests/unity/INDEPENDENT-FITTING.md)。

常规构建直接使用仓库内已编译的资源。重建时由 `src/HS2Manager.NativeCreation/Standalone/` 中的 C++ 编译器处理 OBJ、形变、蒙皮、服装、贴图和默认卡。PowerShell 负责下载、压缩和生成校验清单。两个 MakeHuman CC0 归档首次下载到 `artifacts/standalone`，版本和 SHA-256 见 `scripts/assets/StandaloneRecipe.json`。许可和来源见[第三方声明](../THIRD-PARTY-NOTICES.md)。

```powershell
$build = Join-Path $env:LOCALAPPDATA 'HS2Manager/CppBuild/standalone'
.\scripts\build\Build-Cpp.ps1 -SkipUi -BuildDirectory $build
$tools = Join-Path $build 'modules/src/HS2Manager.NativeCreation/Release'
$out = Join-Path $PWD ('artifacts/standalone/rebuilt-' + [Guid]::NewGuid().ToString('N'))
.\scripts\assets\Build-Standalone.ps1 -Compiler "$tools/hs2_standalone_assets.exe" -Output $out
& "$tools/hs2_standalone_asset_checks.exe" scripts/assets/portraits src/HS2Manager.NativeScene/Resources/Standalone "$out/character.hsm"
```

重建写入新目录，不覆盖仓库资源。最后一条命令逐项核对几何缓冲、关节、服装绑定和两张默认卡，检查贴图尺寸并报告像素差异。原生位图过滤和压缩与旧工具不同，整包哈希可能变化。替换资源时须连同同批次的 `manifest.json` 一起更新。

运行 `scripts/build/Build-Cpp.ps1` 执行 CTest。运行 `scripts/package/Publish-Cpp.ps1 -PreviewTest` 额外检查男女预览、修改后的画面、FBX 回读和自制 MOD 安装回退。测试使用专用临时资料库，无需真实用户数据。游戏内兼容性需单独验证。
