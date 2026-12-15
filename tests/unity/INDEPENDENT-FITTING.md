# 独立预览拟合与回归

正常预览只需要独立程序、人物卡及其配套 MOD。本文的命令用于开发和测量。以下流程全部使用已导出的对照画面和机位记录，不需要指定游戏路径。请把个人卡片、MOD、截图、试验缓存放在发布目录以外。

## 1. 核对来源并重画

在仓库根目录使用 PowerShell。示例中的 `$bin` 是解压后的独立发布目录。对照目录下每个采集子目录包含同一张卡的 `fixture.json`、素材清单、四视角图及相应的空背景。目录结构见[捏人场景静帧对照](MAKER-PARITY.md)。需要 Python、NumPy、Pillow、SciPy、scikit-image 和 msgpack。轮廓、运动和材质细节测量还需要 OpenCV。

```powershell
$bin = 'D:\Tools\HS2Manager'
$cards = 'C:\Users\sky\Downloads\hs2'
$captures = 'D:\Comparison\captures'
$out = 'D:\Comparison\round01'
$lib = "$bin\Data\Library"
New-Item -ItemType Directory -Path $out
python tests/unity/maker_dataset.py $cards $captures "$out/dataset.json" --pattern 'continuous26-game-*' --expect 79
python tests/unity/maker_diagnostics.py "$out/dataset.json" "$out/plan.json"
& "$bin/HS2MakerRender.exe" $lib --batch "$out/render" "$out/plan.json"
python tests/unity/maker_diagnostics.py "$out/dataset.json" "$out/diagnostics" --renders "$out/render" --jobs 3
```

`--pattern` 选择采集子目录。不同批次应使用各自的新目录，保证同一哈希只有一份对照。输入卡片和配套 MOD 的 SHA-256、机位、渲染器模式、相机尺寸、视角顺序、独立程序标记或实际加载的 MOD 数量不符时，先解决输入问题。正式渲染计划仅指定原卡和相机记录，部件图取自独立场景。

对照工具生成 `diagnostics/summary.json`、`views.csv` 和按卡片哈希命名的明细。检查 `groups.all` 以及全身、近景和各角度的分组。每个视角须同时达到 SSIM ≥ 0.99 和平均通道绝对误差 ≤ 2（0–255）。79 张卡共 316 个视角，平均分无法代替逐视角判定。写完报告后返回 1 表示数值验收未通过。异常退出或报告不完整时，不能把已有样本计作完整回归。

- 正式评分使用双方前景的并集，前景为相对各自背景最大通道差超过 4 的像素。SSIM 为 RGB 三通道 7×7 局部值的均值。比较时不平移、不扭曲画面。
- `fixedForeground.anchor` 和 `fixedForeground.core` 分别固定为对照图中超过 4 和 35 的像素。光晕、透明度或替代模型的覆盖率变化不会影响这两个分母。轮廓还单列 4、35、55 三个阈值的重合度和面积差。
- `contrast` 在同一组固定像素上比较 RGB 各通道的 7×7 局部标准差，并给出逐像素绝对差。先检查轮廓和几何再看细节。降低局部对比度可能掩盖高频误差，增加噪声也可能扩大标准差，两者都需要单独排查。
- `loss` 将 1 − SSIM 按实际影响权重分摊。标签来自独立程序的部件图。没有独立网格但对照图中存在强前景的像素列为 `gap`。先查材质透明度、轮廓位置与资源缺失记录，不能仅凭空洞判定缺哪个模型。
- 缺失引用、未匹配模型、前景为空是不同问题。即使独立替代发型可见，也不会据此把原始资源判为已找到。

## 2. 开发工具与稀疏采样

在已配置的 CMake 构建目录显式编译下列开发目标。这些工具不随正常发布包分发。FXC 来自 Windows SDK。试验程序须与同轮的正式渲染程序使用同一份独立模型和着色器。

```powershell
$build = 'D:\Build\modules'
cmake --build $build --config Release --target hs2_maker_trials hs2_maker_surface hs2_maker_chains
$dev = "$out/tools"
New-Item -ItemType Directory -Path "$dev/Resources", "$dev/native/win-x64"
Copy-Item "$bin/Resources/Standalone" "$dev/Resources/" -Recurse
Copy-Item "$bin/classdata.tpk" "$dev/"
Copy-Item "$bin/native/win-x64/7z.dll" "$dev/native/win-x64/"
$release = "$build/src/HS2Manager.NativeCreation/Release"
Copy-Item "$release/hs2_maker_trials.exe", "$release/hs2_maker_surface.dll", "$release/hs2_maker_chains.exe" "$dev/"
$tool = "$dev/hs2_maker_trials.exe"
$kernel = "$dev/hs2_maker_surface.dll"
$data = "$out/dataset.json"
$cache = "$out/scene-cache"
python tests/unity/maker_motion.py plan $data "$out/samples.json" --step 3 --cache $cache
& $tool $lib "$out/samples.json" "$out/samples"
```

缓存仅用于本地试验。在独立模型、可执行程序、卡片、时间或配套包索引变化后重新生成。缓存占用随卡片复杂度变化，空间不足时可省略 `--cache`。正式对照和最终候选回归使用原卡重新组装场景。禁止把缓存、开发程序、用户样本或参考图复制进发布包。

`sampleStep` 仅支持原分辨率、全画面和原始着色器。采样结果包含独立网格的可见点、UV、绑定坐标、姿势坐标、关节权重、材质类别和卡片滑杆。严禁将对照图片当成运行时贴图、背景、几何或相机补偿输入。拟合只产生多张卡共享的参数，候选必须重新绘制和评分。

### 配套 MOD 结构与垂坠

```powershell
& "$dev/hs2_maker_chains.exe" $lib $data "$out/chains" --channels
```

工具只检查卡片引用的配套包。清单按槽位列出骨链根节点、排除节点、重力和弹性等参数，以及启用的渲染器引用的本包材质。清单中有记录的部件可能在最终画面被隐藏。请结合独立场景的可见采样和槽位报告判断影响范围。默认只读贴图头，指定 `--channels` 后对部分本包贴图计算各通道的均值、标准差、水平及垂直相邻像素差。文件引用跨包时不会追踪到原程序目录。

另建一份不含 `sampleStep` 和 `probeStep` 的计划，设 `drape` 为 `true`，可在一次装配中测量配套包骨链的静态垂坠。例如以下变体依次使用生产强度、关闭骨链偏移、按比例减弱、将前发强度单独设为 0.5。

```json
[{}, {"drape":{"scale":0}}, {"drape":{"scale":0.7}}, {"drape":{"fringe":0.5}}]
```

`scale` 按比例调整，`all` 对所有组指定绝对值，两者不能同时出现。`top`、`skirt`、`other`、`backHair`、`fringe`、`accessory` 使用绝对值覆盖该组。有效强度为 −2 至 3。独立库只保留烘焙后的静态结果。试验工具额外保存稀疏形变，缓存与生产装配隔离。

## 3. 误差定位

以下各项可分别运行。先用轮廓和可见表面检查相机、姿势与几何，再定位材质和光照。正式分数始终来自未经配准的原尺寸图。

```powershell
$samples = "$out/samples"
$render = "$out/render"
$diag = "$out/diagnostics"
python tests/unity/maker_slots.py $data $samples $render "$out/slots.json" --jobs 2
python tests/unity/maker_motion.py extract $data $samples "$out/motion" --jobs 2
python tests/unity/maker_motion.py fit $data "$out/motion" "$out/pose-fit.json"
python tests/unity/maker_outline.py $data "$out/edges" prepare $render $diag $samples --jobs 3
python tests/unity/maker_outline.py $data "$out/edges" fit sleeves "$out/edge-sleeves"
python tests/unity/maker_surface.py $data "$out/fields" --library $kernel prepare $samples --jobs 2
python tests/unity/maker_surface.py $data "$out/fields" --library $kernel fit "$out/body-fit.json" --probe "$out/body.json"
python tests/unity/maker_joint_fit.py $data "$out/fields" "$out/joints/fit.json" --library $kernel --probe "$out/joints/probe.json"
python tests/unity/maker_attachments.py $data "$out/fields" "$out/edges" $samples "$out/attachments.json" --library $kernel
python tests/unity/maker_guided.py $data "$out/fields" "$out/edges" "$out/motion" $samples "$out/roots-fit.json" --library $kernel --groups roots --filtered-only --probe "$out/roots.json"
python tests/unity/maker_guided.py $data "$out/fields" "$out/edges" "$out/motion" $samples "$out/pieces-fit.json" --library $kernel --groups mounted --guide .091 --contour .102 --ridge .0025 --limit 965 --iterations 23 --probe "$out/pieces.json"
$shader = "src/HS2Manager.NativeRendering/Shaders/Independent.hlsl"
python tests/unity/maker_drape.py $data "$out/fields" "$out/edges" $samples "$out/drape/fit.json" --library $kernel --shader $shader --probe "$out/drape/probe.json"
python tests/unity/maker_contours.py $data "$out/fields" bodice "$out/bodice" --library $kernel --limit 469 --strength 0.000083 --iterations 24
python tests/unity/maker_texture.py $data $render $diag $samples "$out/texture" --jobs 2
```

- 运动估计检查双向光流、局部相关性和不同视角的投影残差。不要把光流当作渲染位移，也不要把配准后的图拿来评分。
- 轮廓拟合按法向匹配多档可见边缘。局部表面拟合在多尺度图像上比较小块，用独立骨骼的投影导数和共享滑杆拟合。躯干、腿、袖子和发型可单独试验。`bodice`、`armhole` 用于已修正基础身材之后的残余偏移。查看 `fit.json` 中训练组和保留组的变化。局部拟合无改善时不会输出可直接运行的候选。
- `maker_texture.py` 比较两侧共同可见且远离边界的区域，报告亮度、对比度和四档空间尺度的细节及相关性。这种筛选用于定位细节损失，不能替代正式评分，也不能说明被遮住的部位正确。
- `maker_slots.py` 先核对相机、参考图摘要以及正式渲染和采样控制图的完整 PNG 摘要，再按实际标签和可见三角形估算各槽位对总误差的影响。配饰按挂点分区，保留原卡中的槽号、主骨骼、材质标签和挂点来源。`estimatedLoss` 使用稀疏网格面积加权，叠层透明材质的归属有歧义。空缺、混合边缘与无三角形区域不参与分配，不能将这些估计相加代替正式评分。
- `maker_attachments.py` 以独立挂点为原点，拟合刘海、头饰、背饰和手臂挂饰的位移。对大幅遮挡同时检查 `outlineGainPx` 和 `patchGain`。前者是法向距离减少的像素数，后者是多尺度局部匹配改善量。
- `maker_guided.py` 将多尺度局部匹配、带方向的轮廓距离和双向光流联合拟合到绑定空间。`motionGain` 是按每单位 112 像素归一化后的误差减少量。`outlineGain` 为原尺寸轮廓距离减少的像素数。普通发片用 `roots`，头部挂点的发束用 `mounted`，`--filtered-only` 仅限制试验着色器影响细发遮罩。任一指标在两个分组都有改善时才可生成试验方案。局部指标可能与最终画面不一致，需要用第 4 节的完整回归决定是否保留。
- `maker_drape.py` 用每个槽位的绑定范围共同控制里衬、饰边与主体，联合拟合局部图块和轮廓。单独验证时可传 `--groups skirt rear`。试验规格使用 `slotBounds` 和共享滑杆输入，常规预览无需读取拟合文件。只有训练组和保留组局部匹配同时改善的候选才会导出。全视角回归仍须按第 4 节运行。
- `maker_photometric.py` 对局部 RGB SSIM 和颜色残差求曝光方向导数，用 `normal_equations` 投影到独立材质基函数，再用 `response` 求带正则项的增益。只连接同类材质的相邻有效采样点。图像边界上的窗口使用与正式评分一致的对称延伸。
- 对同一帧需要进一步分析时，可以生成分层的独立着色器采样。采样层记录表面朝向、反射、金属度、阴影、透明度和发丝参数等。混合材质或边缘的值可能来自多个表面。

```powershell
python tests/unity/maker_material.py $data plan "$out/material" --step 3 --cache $cache
& $tool $lib "$out/material/plan.json" "$out/probes"
python tests/unity/maker_material.py $data verify "$out/material/plan.json" "$out/probes" $render "$out/probes-ok.json"
```

`probeStep` 与 `sampleStep` 使用相同的像素中心，二者分开运行。每层按行存储紧密排列的 8 位 RGB，每个维度的采样数向上取整。层名和顺序见 `plan.json`。首层保持原始着色器，核验程序要求它与同轮正式 PNG 对应点逐字节一致。这里不加载参考图片，也不对诊断层输出 SSIM。

分层采样核验通过后，以下命令比较训练组的局部亮度、结构、颜色偏差和对比度。拟合器重新核对正式渲染、采样和参考图的摘要。每个表面的响应由独立材质、可见度和光照特征决定。保留组不参与拟合。只为局部损失下降的类别生成控制量。输出的 `fit.json` 提供拟合时的近似损失、选取的特征和系数，最终改进需要实渲确认。

```powershell
python tests/unity/maker_material_fit.py $data $render $diag "$out/probes" "$out/probes-ok.json" "$out/lighting" --limit 120
python tests/unity/maker_tune.py $data $diag "$out/lighting/probe.json" "$out/lighting-search" --tool $tool --library $lib --cache $cache
```

### 多滑杆关节拟合

`maker_joint_fit.py` 复用表面采样和四级局部误差，输出脊柱、手臂、腿部和头颈的通用修正。它按卡片保存稀疏投影，前向和梯度计算分别应用滑杆矩阵及其转置，避免按滑杆数量复制可见点。左右肢体按镜像成对拟合，额外保留受约束的非对称量。位移、伸缩与转角使用独立的界限。远端顶点按绑定距离平滑衰减，减少裙摆等远离关节的部位被拉动。

默认每组每视角最多 525 个采样点，四个尺度各迭代至多 22 次。指定 `--groups upper lower` 可以单独拟合四肢。训练样本与保留样本按整套配套 MOD 分离。仅当两组的加权局部误差都改善时，才将该部位写入试验着色器。

局部评分只用于生成候选。使用下一节的搜索命令时可将配置文件换为 `$out/joints/probe.json`。该文件记录了拟合所用的分组和零影响对照。正式网格变形还会更新法线、切线和形变梯度，合入后需按第 1 节重新渲染并比较所有原卡。

## 4. 分阶段搜索与验收

只运行自己创建或明确受信任的试验计划、着色器和本机编译的测试库。在项目外使用新的输出目录。下面以通过局部拟合的衣片控制量为例。

```powershell
python tests/unity/maker_tune.py $data $diag "$out/bodice/probe.json" "$out/search" --tool $tool --library $lib --cache $cache
```

1. 按共享素材对卡片分组。保留组既不参与拟合，也不进入初筛。以候选规格的 `screen` 段为准，可用 6 张代表卡、半分辨率、40 组参数，保留 12 组。
2. `adaptive.method` 可以使用 `least-squares`、`bayes` 或 `cma`。最后一种需要 Python 包 cma。试验参数按槽位注入已编译的候选着色器。需要时给初筛指定归一化矩形 `roi`，GPU 回读保留 SSIM 窗口所需的边缘。使用 `--through screen` 或 `--through validate` 可单独检查阶段耗时和排名。
3. 第二轮可在 14 张卡上复查并保留 2 组。最终在所有卡和原尺寸四视角上同时复查基线与候选，不继承裁剪、缩放或视角子集。各阶段使用新进程，同阶段的不同候选复用场景与 GPU 资源。
4. `decision.json` 记录候选、未参与拟合组的增量、逐一移除素材组后的稳定性和实际采用的方案。候选须在整批和保留组上同时提高 SSIM、降低 MAE，并通过轮廓、固定前景及最坏视角的检查。没有通过的方案时，`selected` 为 0，保留基线。试验程序不会自动改写应用代码。
5. 参数合入独立程序后，重新执行第一节的正式批处理，核对实际程序和试验结果。搜索选中候选仅表示通过相对改进检查。`numericPass` 仍要求全部视角通过绝对指标。异常退出、对照资源不一致或缺少视角都不能作为验收通过的证据。

在试验规格中指定 `neutral` 可检查着色器改造本身有没有改变基线。数组下标对应参数槽，`[]` 表示全部为零。各阶段将未改动的程序和中性着色器分开渲染。包括固定区域对比度在内，十一项指标中任何一项偏差超过 `1e-10` 时停止实验。这项检查只比较指标，正式复核仍需要检查输出图像摘要。

用 `--through screen` 或 `--through validate` 完成部分实验后，可以在新目录中继续。下例从刚才生成的筛选目录继续。只使用本人生成并保管的试验记录。

```powershell
python tests/unity/maker_tune.py $data $diag "$out/bodice/probe.json" "$out/full-check" --tool $tool --library $lib --cache $cache --resume-from "$out/search"
```

继续试验时核对数据集、方案、候选着色器、测试程序、独立素材、卡包和已完成阶段的输入输出摘要。每组分数都从逐视角原始记录重新计算。查看 `*-scores.json` 的 `reused` 和 `renderedFrames` 判断实际节省的渲染次数。尚未产生完整记录的阶段会重新运行。记录不一致时拒绝复用。最终回归总是从原卡重新装配并渲染全部视角。

开发工具的合成测试可以独立运行。

```powershell
$env:HS2_SURFACE_TEST_DLL = $kernel
python -B -m unittest discover -s tests/unity -p "test_maker_*.py"
```
