# 独立运行与人物预览开发清单

## 当前目标（2026-12-17）

导入人物卡时自动识别随卡素材和 MOD，直接使用与人物卡引用匹配的原模型、贴图、材质和配饰。独立运行意味着无需安装游戏。角色包自带的资源是还原角色的首选来源。

- **随卡资源优先。** 导入单张 PNG、拖入角色目录或从压缩包预览入库时，自动保存可用的配套素材。先匹配角色自己的资源，再匹配所选包内共享的资源。同一 MOD 的不同版本按角色隔离。
- **按缺件替代。** 已有原模型时保留模型，缺少贴图只处理缺失的贴图。仅在原件缺失、损坏、不兼容或无法确定对应关系时使用近似外观，并提示原因，允许手动补充。只有 PNG 的人物卡仍能独立使用。
- **保持一致。** 入库后移走下载目录，预览、编辑、另存重开和模型导出仍应使用同一套随卡资源。原卡和原始素材保持只读，不执行包内插件 DLL。
- **分别验收。** 随卡组优先核对实际使用的模型与贴图来源，并检查是否误用替代资源。纯 PNG 组单独评估缺件时的表现。两组都保留固定机位和自动取景的画面检查。

## 历史基线

本轮从 2026-12-15 的 `1d03e1e` 开始。启动前 Git 没有列出本地修改或未跟踪源码。使用单独的 Release 构建、数据目录和资料库。回归产物存放在本机 `artifacts/card-parity/dev-1215-2250/`，不随便携包分发。

## 验收口径

分别检查独立运行、显示完整性、视觉还原。正式评分复用原卡 SHA-256 和对应 1080p 固定机位，不裁切、不配准，前景取两端与各自背景相差超过 4 的并集。每个视角同时满足 RGB SSIM ≥ 0.99 和通道 MAE ≤ 2（满量程 255）才算通过。保留近景、最差样本和重复采集不稳定项。另做自动取景、部件覆盖、动作和真实彩色画面复核。

| 基线检查 | 当前结果 | 证据与下一步 |
|---|---|---|
| 样本来源 | 79 张卡，1,013 条配套记录，全部通过输入校验 | `dataset.json`、`plan.json`、`bare-plan.json`。独立复制 PNG，原件只读 |
| 编译与运行 | Release 全新构建通过，22/22，7 次 UI 检查通过 | Build-Cpp、CTest、WinUI 空库及恢复、独立工程及 FBX 回读 |
| 最新装配 | 30 张未解析、13 张未匹配，并集 37 张。纯 PNG 79 张缺引用、14 张未匹配 | 两组各 316/316 非空，见 base-mod-coverage.json 和 base-bare-coverage.json |
| 参照画面 | 已有 79 组四视角，包含 19 组仅近景 | 重渲染平均 SSIM 0.628966，最低 0.318949，MAE 16.9209，轮廓 IoU 0.815468，严格通过 0/316 |

## 开发与验证

表中“已有”指在起始代码中确认存在的功能。通过与否以本轮验证记录为准。源码路径省略 `src/HS2Manager.Native` 前缀。

| 优先级与功能 | 状态、已有内容和缺口 | 相关文件 | 修改与下一步 | 验证方法与结果 |
|---|---|---|---|---|
| P0 启动、设置、迁移和空库 | 已拦截安装目录与遗留路径，校验清单、模型、classdata 和贴图，隔离旧数据 | Core/Library/StandaloneLibrary.cpp、App/Application/NativeStartup.cpp、Scene/Character/MakerProfile.h | 限制旧路径，统一缺件提示，保留旧数据 | 空库、残留配置、离线迁移、破损文件通过 isolation-build |
| P0 发布与设备 | 已有离线资源和 D3D11 软件回退，已核对首版便携包 | scripts/package、Rendering/Device、Creation/MakerRender.cpp | 检查正式运行依赖、拦截游戏文件和开发产物 | portable-p1 验证解压、启动和 WARP 男女 8 图，待最终复测 |
| P0 角色与 MOD 工程、导出 | 独立工程和导出已接入角色资源快照，导出保存资源诊断并移除本机路径 | Creation/CreationService.cpp、Core/Export、Export/Model、App/Editor | 保留随卡资源，使预览、保存和导出使用同一来源 | supplement-ui 男女新建、编辑回读、快照再开及导出通过，9 张 k161 FBX 复测，2 张 Blender 实测 |
| P0 单卡、文件夹、压缩包 | 单卡、目录和压缩包沿用分层选包，限制安装目录和旧版散文件 | Core/Preview/TemporaryPreviewSession.cpp、PreviewResourceContext.cpp | 明确私有与共享边界，验证同 GUID 多版本 | 临时预览检查通过，覆盖目录、压缩包、同 GUID 版本、错误和取消 |
| P0 持久化、补充与刷新 | 已支持私有索引、补包、损坏检测和保留损坏副本的修复 | Core/Library/CardPackages.h、StandaloneLibrary.cpp、FileService.cpp、Core/Editing/EditService.cpp、App/Application | 只更新当前卡的索引，去重、重读、保留原卡引用 | supplement-ui 同名异版、原件只读、损坏、修复通过，继续检查改名和散贴图 |
| P0 逐引用诊断 | 已拆分预检状态和装配结果，读包移到可取消的后台线程 | Core/Mods/ModIndex.cpp、Scene/Character/CharacterCatalog.cpp、IndependentCharacter.cpp、App/Preview、Creation/MakerRender.cpp | 记录来源、清单、资源包、模型、材质、替代、隐藏和建议，贯通详情与渲染 | diag-ui 22/22 和 7 次启动通过。12 卡双模式图片与基线逐文件相同，继续测实际缺件及隐藏 |
| P1 男女基础模型、五官、体型与骨架 | 已拆开重复形变，仍需校正方向和局部视觉差异 | NativeCreation/Standalone/StandaloneGeometry.cpp、Scene/Character/IndependentChannels.h、IndependentMorph.h、IndependentRig.h、IndependentAppearance.cpp | 测全滑杆响应、极值、左右与联动，针对失效项修正 | region2 男女 175 项均响应，17 对近重复降至 0，方向量级警报归零，继续视觉复核 |
| P1 发型 | 已有随卡发束和自动替代，需加强贴合、选择与辨识度 | Scene/Character/IndependentHair.cpp、IndependentWearable.cpp、IndependentTexture.cpp、App/Preview | 检查前后侧及配饰发束，增加独立替代选择，保存到卡外 | k161 9 张实载，8 张发型材质完整，16 号缺一张遮蔽。6 种独立发型可选，txn2 跨索引另存和恢复通过 |
| P1 服饰、鞋与配饰 | 已有分层遮挡和共享形变，仍有未匹配配饰 | Scene/Character/IndependentCostume.cpp、IndependentFitting.cpp、IndependentDress.cpp、CharacterExtensions.cpp | 查子网格、挂点、姿态、遮挡及鞋跟，按部件改进 | move3 多动作回放，drape 仍有 6 张卡共 13 处配饰未匹配。继续检查领口和裙摆 |
| P2 材质和灯光 | 已有阴影、环境遮蔽、分区染色和抗锯齿，细节误差待量化 | Rendering/Pipeline/IndependentFrame.cpp、Rendering/Shaders/Independent.hlsl | 在几何回归后检查皮肤、眼、发、布料、金属、透明度和线性空间 | drape、iris5、ring4、silk4 彩图及分部位误差见下。目标引擎导出继续复测 |
| P2 扩展和物理 | 已有多类扩展读取及静态垂坠，运行时覆盖待查 | Scene/Character/CharacterExtensions.cpp、CharacterPushUp.cpp、IndependentDrape.h、Scene/Runtime/CharacterRuntime.cpp | 按样本记录 ABMX、MaterialEditor、贴图、配饰、动作、碰撞的有效与未适配项 | move3 14 卡 4 动作无累计漂移，持续检查换装。只读扩展数据 |
| P3 预览交互 | 已有窗口、相机、编辑和可见性控制 | App/Preview、App/Editor、App/Views、App/Export | 核对双击、机位、平移缩放、并排封面、灯光背景、质量、截图和诊断 | launch-ui 8 项通过，启动参数和同一进程复用已验证，待最终便携包回归 |
| P3 性能与生命周期 | 已有后台工作线程、取消和临时资源租约 | App/Preview/NativePreviewWorker.cpp、Core/Preview、Scene/Assets、Rendering/Device | 控制解包、重复扫描、缓存驻留与设备释放 | vaxis3 冷热缓存 24/24 RGB 一致，持续检查切换、内存和退出清理 |
| 全程回归与交付 | 数据已配对 | tests/unity、tests/HS2Manager.Cpp*、scripts/package | 内置男女、裸 PNG、随卡、缺件、复杂配饰、扩展、留出组及其他作者分组 | 新增外部男卡四视角，无对应实机图，单列功能测试。每阶段记录四视角、退化项及异常 |

## 迭代记录

- 已确认起点与历史审计所用工作区不同。已核对原始输入并生成独立测试副本。后续只使用新构建的结果作为增量对照。

- isolation-build、diag-ui、supplement-ui 各自 22/22 CTest 和 7 次 WinUI 启停通过。新增异常恢复文案、包校验、共享资源限制、逐引用状态、手动绑定和独立发型偏好。正式启动没有读取开发用的游戏目录。
- p0 原样本重新输出随卡、裸 PNG 各 316 个彩色视角。两组覆盖均通过，旧口径的缺引用及未匹配卡数保持 30/13 和 79/14。新诊断在随卡组另识别出 102 条缺主贴图的发束，分布在 30 张卡。随卡平均 SSIM 0.619726，最低 0.318949，MAE 17.9604，IoU 0.812936，严格 0/316。只有两张分数下降，编号 27、28 的参考图和旧图均未画头发。新图补齐发型但发顶和额发有异常。保留实机原图和所有分数。
- added 单独检查 23 张显式补充组。k161.zipmod 仅 3633 字节，清单与三张 CSV 不含模型。已通过本机用户明确授权的外置资源包验证 9 张卡的原始发型模型和贴图读取。36 视角 SSIM 0.57857 → 0.57783，MAE 18.20989 → 17.88341，IoU 0.82152 → 0.82625。整个 23 张补充组 SSIM 0.61155 → 0.57414，17 张下降，素材结构、遮挡和实机本身缺件都需复核。补充文件只在测试库中，绝不进入正式程序。
- shape1、shape2 拆分眼角、鼻梁、脸颊、下颌和分段躯干的形变方向与区域。tests/HS2Manager.CppCreationChecks/SliderResponse.cpp 对 0.1、0.5、0.9 三个位置的最终世界坐标做测量。相似度用位移余弦绝对值 ≥ 0.95，方向、幅度是复核线索。12 张代表卡 SSIM 起始 0.67298，第一轮 0.67189，第二轮 0.67149。已看彩色图，保留局部滑杆改进，继续处理男卡眉眼、鼻尖及轮廓偏移。不能把覆盖率当作画面还原度。


### 第一批装配与参数回归

- 已修正外部男卡前后发编号与独立整套发型编号混用，扩展六种可选分束发型。当前缺模型时会显示实际替代版型，原始 GUID 及编号保留。已验证原卡不变、临时和持久化选择、k161 补充后优先使用原件；仍待改善发型贴合、顶发接缝及刘海长度。
- shape4 在内置男女上完成 59+59 脸部、33+24 身体滑杆测试。175 项均有可测顶点位移，无相似方向冲突和主要方向告警。只衡量几何响应，幅度仍需独立参考。与同一版发丝材质的 fiber2 八张交集卡相比，平均 SSIM 0.67795 → 0.67793，MAE 16.05584 → 16.06302。面部和躯干各项见 IndependentChannels.h 和 IndependentContours.h。
- 只读清点本机 33 个角色清单包的 1676 条记录。在独立程序中按类别、卡内挂点、两级变换和配色生成几何，源码为 IndependentOrnament.cpp、IndependentGarment.h、IndependentAssets.h 和 CharacterCatalog.cpp。orn1 完成旧口径 13 张未匹配卡的 52 视角，31 个未匹配槽中 18 个已有独立替代，其他 13 个在 6 张卡上，原值均为 99999999，不推断为内置配件。20 号护颈及 25 号腰甲已查看；四肢、饰件和挂点仍需动态验证。
- 已完成头部中心挂点及独立遮阳帽阴影，修复镂空额饰误投影。检查 IndependentFrame.cpp、Independent.hlsl、IndependentCharacter.cpp、IndependentTexture.cpp 及 MakerRender.cpp。PBR 实验存在高频细节、局部过曝、装甲与躯干错位，尤其 0、16 号四视角 SSIM 退化，仍需调整。pbr5 不能作为达标版本。美术调整基于材质通道与网格语义，诊断渲染器只记录采样统计。
- 添加了 AdditionalAccessoryControls 显示规则解析后的独立联动，按实际服装槽位计算，多级联动防止循环。相关用例在 tests/HS2Manager.CppCreationChecks/Standalone.cpp。下一步用批处理自动取景、姿势和几何检查验证。插件只读数据，不执行 DLL。

### 第二批回归与便携验证

- 以原库输入、未修改的机位和阈值运行 p1。79 张、1013 条 MOD 记录，随卡和纯 PNG 分别为 316/316 非空。旧诊断口径的缺引用卡 30/79、未匹配卡 6/7，随卡并集 33，纯 PNG 并集 79。随卡原引用另有 102 条不完整材质。真实缺包和替代部件分开统计，不能把显示替代品算作恢复原件。
- p1 随卡 SSIM 平均 0.614900，最低 0.308059，MAE 18.2182，IoU 0.813029，0/316。76 张卡的四视角 SSIM 均值较 base 下降超过 0.000001。主因是对照缺发的 27、28 号现在有完整头发、金属和织物的光照、头发细节与形状差异。没有剔除任何卡。单独补充组 added3 的 k161 九张卡均读到原件，SSIM 0.55737，MAE 21.09820，IoU 0.81846，9 张均较 base 下降，底层着色与贴合仍需改进。
- 发现旧材质的打包遮罩被新的反射分支误判为通用金属图，且自发光未按 G 通道遮罩衰减。66 号护甲因此过曝。已在 IndependentFrame.cpp 与 Independent.hlsl 修正，sky1 中该卡 MAE 降低 20.10。shine1 的 16 张交集平均 SSIM 0.57799，MAE 19.06542，IoU 0.83319。仍需改善头发贴合、衣物层次与肖像阴影，不能把单项提升视作整轮达标。
- CharacterPushUp.cpp 使用独立衣物塑形，4 张卡有实际装配位移，另有 2 张卡保存了启用标记但没有有效目标。CharacterExtensions.cpp、IndependentEffects.cpp、IndependentTexture.cpp、IndependentAppearance.cpp 逐项记录材质、覆盖层、ABMX 等实际接收情况，未应用参数在诊断面板中单列。move3 的 14 张卡四姿势和换装复位后最大顶点漂移为 0，全身前后侧都没有触碰画面边缘。几何相交面积仍需逐件排查。
- CharacterRuntime.cpp、IndependentCharacter.cpp、NativePreviewWorker.cpp 加入左右眼独立注视骨骼和视域限制。测试转头、闭眼、挥手、复位，修复相机移出侧视域时瞳孔跳向反侧的问题。gaze1 的 12 张卡四视角 SSIM 0.57332。IndependentFitting.cpp 新增闭眼法线，着色管线调整上睑展开。gaze2 可见暗块缩小，但仍有亮斑。
- 便携候选 portable-p1 在独立目录打包，22 项 CTest、7 次 WinUI 启停、资源校验、解压、更新兼容、编辑与导出链检查通过。强制软件设备 WARP 的独立副本重画内置男女卡四视角各 720p，耗时 2.59 秒和 2.48 秒，8 张均已查看。仅为本机本轮测试包，未提交或公开发布。

### 临时预览入库与透明材质

- P0 的临时补充、入库和补充包解压已实现。修改 CardPackages.h、StandaloneLibrary.cpp、Core.h、FileService.cpp、TemporaryPreviewSession、PreviewResourceContext.h、NativeActions.cpp、UiEvents.h、MainWindow.xaml 和 TemporaryPreviewChecks.cpp。ZIP、7Z、RAR 由已有解压器处理，含人物卡的多角色包从临时列表选择导入，不在补充时合并异名角色。单张散卡仅复制引用的共享 MOD。导入前验证素材大小和修改时间，导入时按 SHA-256 校验。已测同一 GUID 的版本冲突、重复文件、取消、临时会话销毁后恢复私有材质和替代发型。拒绝多卡补充包时曾留下解压目录，改为本地持有目录并在全部校验成功后交给预览。temp-ui-all 连续 10 次 temporary_preview、22 项 CTest 及 7 次 WinUI 全部通过。未实际点击文件选择器进行交互验证。
- tests/unity/maker_report.py 复核原卡、相机和图像散列后生成两套输入的统计、初始问题卡逐条核验、79 组四列对照和 79 组前后对照。p1-report 中增强诊断口径有 52 张缺件、材质或用途不完整。20、59、73、76 号没有独立头发像素，彩色图确认头发装在其他角色部件里。纯 PNG 固定参考机位存在肖像裁断，单列自动取景验证。
- gaze3 修复了闭眼上睑局部黑块。added4 另补组 9 张 k161 均从原包加载，SSIM 0.55362，MAE 19.28495，IoU 0.83138。66 号金属护甲过曝修正，但 52/53 号侧面刘海过厚。IndependentFrame.cpp 与 TransparentTriangles.h 增加子网格内按骨骼姿势计算深度的稳定分桶，透明通道使用独立索引，测试覆盖 16/32 位索引与非零基址。order1k 为 0.55416、19.3007、0.83124，纯贴图透射的 order2k 降至 0.53574。继续验证透射与鬓发贴合。

### 发型贴合、次级骨骼与材质诊断

- 独立着色器 Independent.hlsl 的透明覆盖率与发丝间透光分开计算，保留原贴图 alpha。IndependentHair.cpp 的 FitTempleLocks 调整重叠鬓发与眼周间距。IndependentMorph 结合轮廓和相对眼高调整下颌、眼位与唇部前突。profile1k 私有补充组 9 张 k161、36 视角为 SSIM 0.55449、MAE 19.35729、IoU 0.83139，严格 0/36。52、53 号的眼角遮挡减轻。侧面唇部回收过多，已收窄回收范围。不能把真实发型包的加载率等同于画面一致性。
- CharacterDefinition.h、IndependentWearable、IndependentDynamics、Animation/IndependentSprings.h、CharacterRuntime.cpp 和 IndependentCharacter.cpp 实现独立阻尼摆动。读取本预制件 DynamicBone 的启用状态、刚度、阻尼、弹性和发束 noShake，按原蒙皮权重拆分固定区域，头发、裙摆和耳坠分开摆动。动作按绝对时间求值，重复切换无历史累积。采用共享转轴与保守的颈肩支撑近似，未复现每条链、全部碰撞器和任意插件逻辑。Standalone.cpp 的分束、混合权重、外部同号骨骼、ABMX 复用和接缝测试通过。
- MakerMotionChecks.h 增加真实蒙皮挂件、头发和衣服与身体相交检测，记录 7 个动作时刻。swing2→swing3 的 14 张卡回到初始姿势，最大顶点位移均为 0。左右转头时与身体相交的发片三角形面积之和由 25.023、17.447 降为 15.100、7.401 平方场景单位。这里计算整个相交三角形的面积，不代表实际穿透面积。6 号和 74 号背面露肩缺口减小，25 号一侧由 1.69 增至 2.85，下一步检查外展双束。对照见本轮产物 collar-back.jpg、collar-front.jpg。
- P0 二次检查发现 18 号随卡上衣 top_33/55 的 _MetallicGlossMap 引用了包内不存在的对象，16 号 lianti3 的 _OcclusionMap 同样缺失。IndependentTexture、IndependentCharacter 和 ModAssets.cpp 改为逐通道检查、不同文件号隔离、记录失败原因并保留可见模型，空引用不报错。channel1 对 13 张服装样本复测，诊断生效，视觉结果与 wear0 同为 SSIM 0.57035、MAE 18.93012、IoU 0.82277，无退化卡。HS2MakerRender 另存材质绑定与 performance.json，报告批量预览里打开临时会话、装配、上传、首次提交、总耗时、进程私有分配及 DXGI 本地使用量。首次提交不包括窗口呈现时间，不代表交互延迟。

### 服装表面与加载成本

- SceneTypes.h、IndependentTexture.cpp、IndependentFrame.cpp、Independent.hlsl 实际绑定两组衣物细节法线、局部光泽、遮罩、UV 缩放、偏移和旋转。支持 DXT5nm 与普通法线，使用三角形 UV 导数计算切线方向，保留纤维高光。MakerRender.cpp 与 Standalone.cpp 检查绑定和材质通道。
- 13 张服装卡的 52 个视角中，wear0 的平均 SSIM、MAE、IoU 为 0.57035、18.93012、0.82277。wear2 为 0.56318、19.02588、0.82308，18 号表面噪点过强，单卡降至 0.4585。wear3 为 0.55549、19.90904、0.82320，灰色过亮。wear4 为 0.56271、19.46775、0.82369，衣物过暗。wear5 恢复局部反射强度并按采样范围抑制细节闪烁，结果 0.56921、18.95228、0.82272，仍有 8 张均值下降，其中 16 号下降 0.0112。袖口纹理可见，16 号胸甲亮度和 18 号上衣形状仍需处理。详见 wear5-front.jpg。
- IndependentCharacter.cpp 和 NativeGpuAssetStore 在单次装配内复用同一包的读取器，LRU 容量 128 MiB，完成后释放。批量模式 performance.json 分开记录各阶段耗时和读取器释放量。13 张样本 channel1 到 wear4 的角色准备中位数由 4078 降至 3708 ms。9 号仍约 7556 ms，其中配饰约 3500 ms、面部约 950 ms。数据包含缓存波动，尚待连续切换及长期内存验证。

### P0 跨包依赖、层级和单卡入库复测

- ModAssets、ModIndex、CardExportDependencies、FileService、TemporaryPreviewSession、PreviewResourceContext、StandaloneLibrary、CreationService 和 CharacterCatalog 统一选择模型、发束和贴图的文件来源。单张散卡入库会保留实际使用的迁移清单，包括目标暂缺时已有的链条。共有路径只匹配同一逻辑全路径，优先本角色层和清单自己的归档。同层多个不同提供者且归属不明时拒绝任选。角色独立整包保留未选中配件以支持换装，单卡清单按内容哈希保存相对优先级，兼容无优先级的旧清单。
- TemporaryPreviewChecks.cpp 复现两次迁移、缺失的迁移终点、禁用迁移、分离发丝图集、跨目录同名资源、同层冲突、用户补充、取消及导入重开。priority3 构建成功，temporary_preview、hs2_core_checks 和 standalone_library 3/3 通过。独立包测试实际包含两份清单、主模型、发丝纹理、同名不同路径和同路径冲突共六项，已修正测试早先漏计的一项。
- added5 以最新依赖解析器复查 23 张开发机私有扩充卡，92 个视角 SSIM 0.552956、最低 0.300028、MAE 21.54870、IoU 0.798764。9 张 k161 绑定原模型，36 视角 SSIM 0.55324，MAE 19.37118，IoU 0.83112。相同阶段不补包时三项为 0.55684、19.68195、0.82542。7 张平均 SSIM 降低，未达验收。16 号的 k161_hair_f40 确实有发丝贴图、法线和遮蔽图，但另一个 top 材质的 _OcclusionMap 对象 8062059917151525658 在 4969 条对象表中不存在，标记原模型已显示、材质不完整。此次本机验证不向发行目录复制或自动搜索游戏文件。
- p2 原包 79 张彩色图复核记录在 review-p2.json。重点复查 27、28（参考缺发），39、50（裙摆材质失真），58（盘发层次），64、65（缺包时的头发和裙摆），67（替代运动装）。结构警告、严重画面差异和可加载率分开记录。

### 发根、发冠和无 GUID 配饰

- IndependentHair.cpp 以头部截面的半径拟合发根，保留相邻发层的高度差，额发分束保留饰链与鬓发的间距。SceneTypes、IndependentTexture、IndependentFrame、Independent.hlsl 增加发束遮蔽、UV 微法线和透光计算。只读核查本机头发和配饰参数的使用方式，未运行游戏代码。crown2 的 19 张样本相对 p2 从 0.58180 升至 0.59121，MAE 由 19.6390 降至 19.5069，IoU 由 0.85455 降至 0.85110。30 号小幅下降。私有补充组 crown2k 的 k161 九张卡由 added5 的 0.55324 提至 0.55509，MAE 19.17089，IoU 0.82792，3 张退化，严格通过 0/36。
- 折射饰件读取独立的立方图、法线、切面、折射率和边缘光，不再把普通染色遮罩用于同一预制件里的折射层。mineral1 偏灰，mineral2 偏蓝，mineral3 内反射产生彩点。mineral4 按反射方向的像素变化范围取样。52、53 号侧面露出发冠，背饰纹理恢复。相对 p2，SSIM 由 0.46141 降到 0.44861，MAE 由 24.876 降至 23.799，IoU 由 0.87766 升到 0.88493。额心星形切面高光不足。开发对照 gem4.jpg、gem3-wing.jpg，不能当作全部卡的结论。
- Core/Serialization/AccessoryData、CardData、Core.h、Core.cpp、Repository、FileService、ModAssets、StandaloneLibrary、CardExportDependencies、ModIndex、CharacterExtensions、IndependentCharacter、CharacterCatalog 共用无 GUID 配饰的原名、占位编号、类别和单卡优先级。扩展配饰和标准槽位均保留，原有 GUID 优先。散卡被动带入的共享包不能用同名占位配饰匹配，用户补充可覆盖，同层冲突拒绝猜测。导出依声明路径和优先级选择跨包提供者。
- name2 的 temporary_preview、hs2_core_checks、standalone_library 3/3 通过。测试包含旧卡名称、不同类别同名、冲突、分离提供包、扩展槽、共享包入库及补充后重开。重渲染涉及的 7 张、28 个视角。54 号两项按名称加载，18、36、50、57、67 号合计 12 项无同类同名条目，78 号一项卡内标记为空。与 p2 相比，含本节头发改动的平均 SSIM 由 0.61157 升至 0.61789，MAE 17.5266 降至 17.2740，IoU 0.81504 降至 0.81360，0 张 SSIM 下降，严格 0/28。下一步检查分离发束图集和材质实际使用的纹理。

### P0 发束图集、材质诊断和导出

- ModAssets、CharacterCatalog、IndependentTexture、IndependentCharacter、CardExportDependencies 和 TemporaryPreviewChecks 增加 TexAB 内命名图、同路径 PNG、同包备用图集的顺序处理。仅按预制件的头发渲染器或配饰发束标志切换已绑定的图，缺主图时允许重建发丝。声明名称、实际贴图、替代遮罩和失败通道分开记录。更高优先级的整包胜过低层同名 PNG。同层明确覆盖图优先，多个无归属提供方不猜测。
- atlas5 在 Release 下通过 3 项专项测试。临时预览 385 项检查覆盖命名为 T1 的透明图、异目录同名、同层冲突、导入重开、含原图的材质及优先级相反的导出。12 张原配套包相对 p2 平均 SSIM 0.58653 → 0.59039、MAE 18.76137 → 18.69006、IoU 0.81949 → 0.81915。9、25、52 号回退。独立补包 k161 组的 36 幅 SSIM 0.551502、最低 0.299421、MAE 19.19296、IoU 0.827211。8 项原件完整，另 1 项为 16 号的遮蔽图缺失。52/53 号相对 crown2k 下降。atlas3 与 atlas5 两组视角指标一致，均严格通过 0 幅。未拿有本机补包的结果替换标准样本。
- 对照 armor2.jpg、armor2-back.jpg、armor-side.jpg 和 armor-face.jpg 可见 0 号护甲高光集中成碎白点，16 号侧面裙摆轮廓、胸前反射和遮罩不正确。下一步修正随卡 UV、镜像变换和蒙皮后的切线。

### P2 切线、相机灯与复合材质

- IndependentWearable、IndependentFrame 和 Independent.hlsl 在拟合后按三角形夹角累积切线，镜像 UV 保留手系，蒙皮后使用余子式变换法线，退化时回退到像素导数。Standalone.cpp 增加索引越界、镜像、偏移及退化测试。tangent1 通过 standalone_library，6 张、24 个视角的平均 SSIM 比 p2 提高 0.00136。
- MakerTrials、TrialSceneCache、maker_surface 和 test_maker_surface 修复动态附加骨骼引起的跨卡关节冲突，缓存保留优先级、替代、遮蔽、发光、纺织细节和 UV。vaxis3 的 Python 检查 7 项通过，6 卡、24 幅冷启动、缓存重放和正式离屏渲染的 PNG 一致。可见面采样重投影最大误差 0.00148 像素。
- 根据本机编辑场景的相机子灯方向对照，在独立相机坐标系中重建主灯、补光与阴影，不带入原场景。IndependentTexture、IndependentFrame 和着色器区分近乎全白的占位透明通道与真实光滑度，修正丝绸法线重复放大、背部重复补光及过宽的涂层反射。camera3 通过 standalone_library，附有 BC3、ARGB、RGBA 和截断贴图测试。
- 同一组 19 张的 p2 → camera2 → camera3 平均 SSIM 为 0.60601 → 0.60845 → 0.60939，MAE 为 17.43053 → 17.65004 → 17.45909，IoU 为 0.81667 → 0.81842 → 0.81953。相对 p2 有 6 张平均 SSIM 下降，25、14、66 号较突出。0 号提升 0.0124，MAE 降低 0.8762。16 号后侧主裙片的采样平均亮度由 64 降至 54，参考约 38，仍需改善纱线方向和多层遮蔽。开发图 cs3.jpg、cs3b.jpg。下一步修正短裙以及躯干比例的跨通道干扰。

### P1 连衣裙和内搭

- IndependentFitting.cpp/.h、IndependentCharacter.cpp 和 Standalone.cpp 按髋部多个连续截面的不透明覆盖识别上衣槽的闭合短裙，保留原卡和可切换的内搭网格。开衩片、半透明衣片、腰带或外部内搭不会被这个规则覆盖。长裙和短裙共用方向导数、形态键两端及法线、切线更新。共用网格只处理一次。
- tail1 增大下摆垂坠后，0 号裙边过长。tail2 改用条件遮挡，只微调外裙形状。两轮均通过 standalone_library。12 张卡共 48 个视角中，其余 11 张帧指标不变，0 号由 0.5766 回升到 0.5895，比改裙前 camera3 低 0.0005。复查 skirt2f.jpg、skirt2s.jpg、skirt2b.jpg 可见下摆外露的灰色横条消失，背面仍存在偏暖色的内衬阴影。完整回归使用 drape 前缀。

### 完整装配复测与局部滑杆

- drape 重画 79 张原配套包和 79 张独立 PNG，两组自动机位均 316/316 非空，无覆盖工具告警。固定机位 316 幅的 SSIM 0.611588，最低 0.288594，MAE 18.25742，IoU 0.81617，严格通过 0 幅。比 p2 均值增加 0.00321，比起点低 0.01738，72 张下降。其中 27、28 号的参考图与起点没有头发，恢复缺件时的替代头发后 SSIM 分别下降 0.328 和 0.270。两张均保留评测。其余偏差集中的部位为 74、75、77 号头发，0、16 号外衣和 52、53 号头饰。
- drape 配套包缺引用 79 条，30 张。未匹配 13 条，6 张。两项并集 33 张。材质不完整 151 条，42 张。独立替代模型 236 个，另有两处替代贴图。纯 PNG 有 1541 条缺引用，15 条未匹配，556 个替代模型。配套包的 55 条未显示记录包含贴图和已停用的部件，需逐项核查，不能都算严重画面故障。
- SliderResponse 增加按绑定关节统计的能量分布、越区和面部串扰检查。结合本机可读取的形变轴向信息校对 IndependentChannels、IndependentCharacter、IndependentContours、IndependentMorph、IndependentProportions、IndependentJointCorrections、IndependentAttachmentFit、IndependentStrandFit、IndependentFitting 和 IndependentWearable。腰高、腰臀深度和前臂不得影响头部局部形状，分离下颌与颏尖，校正鼻翼、鼻尖轴向及眼口响应。EditSchema 明确鼻尖前后。Standalone 检查调腰高时腰部双向位移、双膝脚踝稳定，保留极值及切线有效性检查。
- 独立女卡原有 15 项区域告警在 region1 消除。增加跨网格和面部方向检查后，direction-before 发现 2 项头部漂移和男女各 6 项轴向或符号错误。region2 的 175 个有效通道都有可测变化，无当前检查可见的异常和近重复项。已核看内置男女和外部男卡的 12 幅图 region2-sex.jpg。区域工具 maker_surface、maker_contours、maker_attachments、maker_guided、maker_joint_fit 及单测同步限制后续拟合范围。reg2ut 通过 66 项 unittest，含原生矩阵前向及伴随验证。
- region2 通过 standalone_library。19 张 76 个视角相对 drape，SSIM 0.62183 → 0.61755，MAE 17.55988 → 17.79989，IoU 0.81090 → 0.81052，16 张下降。1 号脸部上移约 20 像素，旧映射用臀部厚度改变整个人的站高，不能恢复这条串扰。继续查待机姿势、角色身高与鞋跟，保留所有失败帧。

### P3 从资源管理器打开人物卡

- 在 `DataLocation.cpp` 与 `Application/Main.cpp` 增加单路径和 `--preview`，支持文件夹、PNG、ZIP、7Z、RAR，可与 `--data` 任意顺序组合。不会改 Windows 的文件关联，也不会把外部文件自动写入资料库。首次窗口等独立资源校验成功再走原有临时预览，库内卡仍按路径、内容哈希和记录身份找回私有配套。
- `Infrastructure/PreviewActivation.cpp`、`NativeWindow` 和 `NativeStartup.cpp` 在原有资料库互斥锁下交接单个路径，拒绝编辑中、工作中、模态框、更新及关闭过程。跨安装或不同用户不共享预览窗口。交接时还未就绪的窗口会提示重试。
- 运行 `native_startup` 通过，`Invoke-CppWinUiSmoke.ps1` 在新目录通过 8 组启动退出，新增女卡冷启动与男卡二次打开，含空格、中文和混合大小写扩展名。UI Automation 在同一窗口确认两张卡均进入可操纵状态，校验输入哈希、临时目录释放及整包可删除。日志 `launch-args.out`、`launch-ui.out`。后续复测真实补充包的窗口和最终便携包。

### P2 发束自遮挡和角膜

- 在 `Rendering/Pipeline/IndependentFrame.cpp`、`Rendering/Shaders/Independent.hlsl` 中用相机主光源生成发束前层深度与四段光密度图，处理层间透射与发丝的二次散射。WARP 或缺少浮点混合能力时使用基本阴影。增加相机转回、阴影关闭再开与新建渲染器同帧一致性测试。独立构建与 CTest 通过，滑杆测试现对无响应、方向、区域及过度相似等告警返回失败码，175 项通过。
- 14 卡同机位试验 `deep0 → deep5` 平均 SSIM 0.55589 → 0.55357，MAE 22.25788 → 22.03839，IoU 0.84020 → 0.84075。12 卡 SSIM 下降。第一版遮挡过暗，第二版减少发丝覆盖反而增加细节损失，调整为保留多层覆盖。亮发背面偏白有改善，仍有发冠发灰。独立补入 k161 的 9 卡另列，SSIM 0.55070 → 0.55220，MAE 19.37935 → 19.33148，IoU 0.82691 → 0.82721，4 卡下降。
- 眼球使用独立角膜层，随眼球视线计算偏移和折射，导出保留烘焙反光。读取本机公开给编辑器的参数变化，分别映射虹膜、瞳孔、高光的位置和宽高。`iris2` 7 卡 28 视角检查中平均 SSIM 0.60287 → 0.60245，MAE 20.74438 → 20.75542，7 卡小幅下降。真实彩色近景显示下眼睑偏平，眼角睫毛过密。内置男女、新外部男卡及 4 张女卡完全闭眼时均无眼球外露，半闭眼时可见面积偏小。下一步按形变后实际眼裂拟合闭眼行程。

### P1 眼睑、表情和发梢

- 在 IndependentFitting.cpp/h、IndependentCharacter.cpp 中按已变形的上下眼睑独立测量闭眼行程，处理重复 UV 点。四片睫毛沿各自毛根转动，按横坐标在下睑 12 列间插值求上睑 13 列的闭眼位置。iris3 观察到外角上睫毛悬空，iris4 修正，见 `e4-lid.png`。四张女卡、内置男女和外部男卡三个眨眼阶段共 84 个视角，七张卡全闭眼的眼球像素均为 0。Standalone.cpp 新增眼裂不对称、接缝、错位索引、上下睑绑定检查，Release 通过。sliders-iris3 男女 175 个参数无警告。
- iris4 加大虹膜后近景锐度和位置误差增加。iris5 按球面位置缩放，保留眼睑几何和角膜独立高光。7 卡平均 SSIM 0.60241 → 0.60261，MAE 20.75954 → 20.75026，仍低于眼部改动前。另组 k161 九卡相对 deep5k 平均 SSIM 从 0.55220 降至 0.55200，9 张小幅退化，MAE 从 19.33148 变为 19.33498。
- 本机 `axes4-samples` 按三像素间隔复核 k161 九张卡所有机位，36 张彩色图同独立渲染器逐字节相同，最差投影偏差 0.00432 像素。16、41 号前额实际由后发模型覆盖。两卡眉间发片到参考图的局部光流中位数分别约向下 21 和 25 像素，仅用于定位。IndependentHair.cpp/h 的 FitCombinedFringe 在额前分段测量发梢和眉弓间距，排除中分、长鬓、内衬及发饰。brow1k 与 iris5k 相比，两卡改善，另外七卡画面不变，SSIM 0.55212、MAE 19.31889，0/36。对照见 reach01.jpg。测试包含同网格、刘海下界、中分和发饰。

### P1、P2 发片染色、发环和法线 UV

- 对照用户本机材质的参数声明，确认 k161 若干发片的法线 U 轴重复 3 次。IndependentCharacter、IndependentTexture 和 IndependentFrame 现在分别保留每组发片的根梢开关、清单发环、材质边缘反光、法线图的独立平铺偏移和采样器。MaterialEditor 的法线 UV 单独改动也生效。Standalone.cpp 增加异向平铺、越界值及发梢染色关闭测试。
- ring1、ring2 在深色发束产生大片白光，ring3 浅发透射斑纹太强。ring4 限制反射范围并修正 UV。k161 9 卡 36 视角较 brow1k 平均 SSIM 0.55212 → 0.55337，8 张升、38 号略降，MAE 19.31889 → 19.35770，轮廓 0.82712，0/36。12 张原包 48 视角 0.53286 → 0.53273，5 张下降，其中 68 号降 0.0048，58 号降 0.0024。16、41 号额前发梢更接近眉眼，层间遮光及浅发高光仍有差异。对照 ring4-face.jpg、ring4k-eval、ring4-eval。

### P0、P1 衣料花纹

- 74、75 号的类别 348 花纹由清单声明的 MainTexAB 目录内单张 PNG 提供。原独立装配跳过此类，导出已有按列解析逻辑。增加 Editing/ClothingPattern.h 与 Character/IndependentPattern.cpp、.h，实现共享属性名、三染色区、重复缝、旋转、布局、透明度、缩小预滤波与独立常用纹样。外部 GUID 缺失时不使用同编号基础纹样。ModAssets、CharacterCatalog、IndependentAppearance、IndependentTexture、IndependentCharacter 分离已解码、实际染入、隐藏与覆盖，跟随衣物开关刷新。使用独立纹样时保留原编号。
- patt-check1 跨包补图、依赖导出和独立库检查 2/2 通过。patt1 八卡四机位，74、75 的 carbonuni 从 unsupported 变为 loaded/applied，74 号白领口恢复细线，6 号有独立圆点与植物纹样，42 号的内层隐藏。对照 ribbon-collar2.jpg。74 号 SSIM 降 0.0009，领口下陷和明暗仍不符。75 号的图案染色发生在全身材质，实机基准机位只包含头肩。下一步检查覆盖、领口和几何遮挡。

### P0、P1 花纹误报与半透明衣料

- EditRules、IndependentCharacter、IndependentTexture 只在合法路径、实际着装和最终非恒等染色时计为图案应用。patt2 四项测试通过，33 号空下装消除误报，74 号有 GUID 的零号衣物保持可用。75、6 号未影响最终染色的花纹不再声称已应用。
- IndependentTexture、IndependentFrame、Independent.hlsl 分开处理双色混合透纱、羽缘、缎面刺绣与普通透明衣物，恢复 DetailUV 的比例和偏移。Standalone.cpp 增加材质判别用例。39、50、45、60、74、75、12、16 号同组 32 个视角，silk0 → silk4，平均 SSIM 0.59734 → 0.59716，MAE 18.06441 → 17.77450，IoU 0.81009 → 0.81222，39、45、74 号 SSIM 下降。第一版透纱丢装饰，第三版亮红发灰，最终保留 39 号缎面纹路和 50 号透纱图案，50 号 MAE 降 2.1964。参见 silk4-front.jpg。

### P0 导出材质和专属包

- Rendering/Materials/IndependentMaterial、Independent.hlsl、Export/Baking/IndependentPbrBake、ExportGpuPass、NativeCharacterExport、UnrealImport 共享预览材质解析和参数绑定，按 UV 烘焙基色和裁切、法线及细节、金属、粗糙、遮蔽、自发光及倍率。逐通道常量检测、内容去重，单轴最高 4096。state1、state2 与 silk4 各 32 张视角 RGB 逐像素一致。ModelExportChecks 增加 WARP 已知像素、无效贴图、取消和真实导出资料比对。
- 直接从路径重开时，CardData 增加整卡摘要，StandaloneLibrary、FileService、Repository、TemporaryPreviewSession 按路径和摘要校验专属绑定。修复 VS 增量链接未更新上游静态库造成的旧导出程序。ModelExport、NativeCharacterExport 和 ModelExportInternal 传递实际部件状态，已适配骨骼提示不计入缺失。fbx6 四项测试通过。9 张 k161 卡 259 个网格，610 个文件校验通过，逐卡和独立预览资源状态一致。0 号头发法线 3072 × 1024，16 号 f40 的遮蔽贴图仍缺失。50 号 19 份材质中 15 份具有非恒定法线、11 份金属或粗糙、14 份遮蔽。详情见 fbx6-exports/results.json。
- blend1 导出 0 号并用本机 Blender 后台重开 16 个网格、62 个表情、89 张打包图，顶点最大偏移 0.000374 毫米。首版渲染灰暗，定位到独立分支未导出实际灯光和环境。下一步复核导出光照，以及资料库重建后编辑与移动专属包。

### P0 模型场景实测与配套包事务

- 新增 Pipeline/IndependentLighting.h。预览、导出共用相机方向，StudioPS 输出独立渲染器的程序化远景、漫反射天光及条灯反射，经 NativeSceneExport、BlenderNative 和 UnrealNative 传递，按库内人物根坐标换基。Blender 后台验证相机、灯光方向和强度、网格、贴图、骨骼、表情与参考点。0 号 Blender 预览相对独立预览 MAE 从 92.177 降至 3.346，主要改善为背景和主灯，裙摆仍略亮。16 号 MAE 5.227，金属衣物亮度仍偏高。这些为目标软件导入误差，不能替代实机对照。
- BlenderImport 仅在本次导入中复用相同文件和色彩空间的图像。blend2 → blend4 打包图像 90 → 32，场景 42.73 → 34.63 MB，渲染像素相同。blend3 → blend5 打包图像 203 → 60，场景 86.76 → 36.38 MB，512 方图 4 像素最多相差 1，重开两个场景最大参考点误差均为 0.000374 毫米。Unreal 此处未作实机验证。
- StandaloneLibrary、CardPackages、FileService、Core、EditService、NativeWindow、NativeActions 增加专属清单的路径所有关系及事务恢复。库内相对路径和额外目录绝对路径均只存摘要。导入先存内容，PNG 提交后才绑定。重建索引后重命名、移入移出隔离区、覆盖、恢复备份、移动至额外目录或搬迁整个独立库保留专属版本。删除、同路径换卡、未提交导入不继承旧绑定。工程快照仍仅用独立 ID。txn2 发布构建无警告，temporary_preview、hs2_core_checks、cpp_model_export、standalone_library 4/4 通过，含两份相同 PNG 的 A 和 B 版本、终止后重放、空库和新数据库的回归测试。

### studio 全量复测与分束刘海

- 重新核对 79 张原卡，1,013 条随卡 MOD。studio 两组 316/316 非空，实际结果见 studio-report/REPORT.md 和 gallery.html。随卡平均 SSIM 0.605700，最低 0.293962（16 号背面），MAE 18.4485，IoU 0.815096，0/316 通过，76 张四视角均分低于 base。27、28 号单卡降幅 0.346、0.270，参考图缺后发，仍保留独立发型。补齐配饰、花纹和发丝后，发束细节更明显，明暗和轮廓误差仍大。
- 缺件或未匹配 33 张（79 条缺引用涉及 30 张，13 个未匹配涉及 6 张），材质不全 151 条涉及 42 张，替代 236，未显示 44。无上述资源或适配告警的 19 张平均 SSIM 0.623648，有问题的 60 张为 0.600016。纯 PNG 缺引用 1541、无匹配 15、替代 556。两组结构告警 0，尚未全量人工复核，不据此推断无异常。
- IndependentHair、IndependentCharacter 与 Standalone 检查斜刘海的 6 组位移旋转和局部响应。bang1 发根露缝，bang2 限定颅顶适配仅用于独立刘海。补入 k161 九张相对 ring4k 平均 SSIM 0.55337 → 0.55392，MAE 19.35770 → 19.32481，IoU 0.82712 → 0.82539。0 号发顶落到参考高度附近，但轮廓 IoU 减少 0.0155。见 b2fix.jpg。独立单束短发在 bob4 分离中间交叉束和耳后的两层，红发亮度对比度更接近参考，64 号 SSIM 0.5620 → 0.5271，MAE 降 0.5134，仍需处理剪影及后发纹理。

### P1 外翻袖与动作穿插

- IndependentCostume 将原双层外翻筒改成内袖与两片肩部褶边，内侧敞口，按肘长避开屈臂轨迹。CharacterRuntime 按可见外翻袖调整待机时上臂空间。Standalone 验证同侧绑定、袖筒与肩饰的半径和顺序。MakerMotionChecks 记录实际蒙皮三角形与身体交叉位置边界、UV 12 × 12 分区面积。
- cm0 → cuff5poses，7 张原包、72 条 MOD、每张 7 个动作采样，复位漂移为 0。64、65 号袖筒相交三角形数峰值从 344 和 125 降为 0。挥手剩余 5 与 7 个三角形的问题经第二次修改消除，见 cuff4poses、cuff5poses。64 号另一裙装待机相交面积比从 7.1% 降至约 0.9%。图见 ruff0.jpg、ruff4.jpg。上衣肩带、领口及靴口还有少量相交，不能视为全身无穿插。缺失的原始服饰和头发仍以独立替代显示。

### P0 眼部引用与 P1 眼色

- IndependentAppearance、IndependentCharacter、Standalone 为 8 种基础瞳孔生成独立图案，渐变遮罩中心与虹膜颜色分算，扩展宽度继续生效。自带 MOD 透明遮罩优先。缺包不用同编号图案，单列缺件和独立椭圆替代，双眼同步时另一独立引用不再误报已应用，保留原始引用与缺件原因。新测试覆盖花纹去重、扩展、异色瞳、遮罩和缺件。
- 21 张眼部样本 pig3，84 个视角 SSIM 0.605203，MAE 19.6715。脸部机位眼区均分从 studio 0.40461 → 0.42174，MAE 27.8061 → 26.6413。眼区局部放大 ink2m.png 和 ink2q.png，66 号绿色、17 号黄绿色、69 号红色已呈现。38 号竖瞳颜色可见，形状仍不够清楚。另补 k161 9 张、36 个视角 0.553925、19.3244，0/36。

### P0、P3 阶段包与本机配套卡

- package-stage 产出 portable-studio/HS2Manager-1.6.1-cpp-win-x64.zip，72,134,687 字节，SHA-256 290128a8f1cd0dee702f63f9d6e5bb254a376740b0de5ca3cc900b8b2d2ceea0。22/22、69 个原生 PE、ZIP 和清单检查、8 次 WinUI 启停通过。warp-studio 全新数据目录男、女软件渲染各 4 视角，见 warp-studio-frames.jpg。仅做本机测试，无推送和发布。
- 另用本机个人数据目录 personal-preview，未改变默认库。personal1 第 9 张的检查脚本因 JSON 字段大小写冲突失败，改为区分大小写的哈希表后 personal2 在同一实际 WinUI 进程打开 9 张 k161 卡 3 轮，27 次文件名、相机可用、模型原配和替代计数校验均通过，无游戏和 CLR 模块，所有卡哈希不变，退出后临时目录为空。personal2.stats.jsonl 各轮平均私有内存 1692.57、1704.39、1709.77 MiB，峰值 2656、2660、2660 MiB。句柄和线程未持续增加，长期内存仍需验证。已生成并读回本机库和 9 张卡的快捷方式，仅引用项目目录中的本机文件。

### P1 上臂缩放与待机站姿

- 30 张补充本机发丝图集的开发对照 pigtex 均渲染成功。SSIM 0.619307，比 studio 同组低 0.00114，7、74 号原图集与独立计算的覆盖对比见 ptexta.jpg、hair-albedo.jpg。补图还会保留发冠下缺阴影及发束发灰的问题。本机游戏文件不在运行库或发布包。
- restall 重新渲染原包 79 张四视角彩色图与可见表面，restflow 使用 maker_motion 的双向一致性检查定位异常。上臂缩放的卡片存在眼位偏高与手腕抬起。其余三张头部坐标不同的参考相机中，19、37、78 号眼位垂直中位差均在 2 像素内。不按镜头差直接挪动角色。保留原始机位和参考，测量只用于开发。
- CharacterRuntime 的 RestingReach 按腕部目标与实际肢段长度求超出量，受限时肩背调整，双脚保持原地，手肘保持原弯曲平面。挥手松开对应侧，标准手臂不改变原先姿势。Standalone 新增手腕、脚底、挥手与复位检查，reach1 测试缺少 sim 命名空间，修正后 reach2 编译和独立库测试通过。
- reach2 6 张 24 个视角，SSIM 0.59644、MAE 16.69871、IoU 0.8168。对比上一次全量 studio，1、58 号 SSIM +0.0209、+0.0284，MAE -1.46、-3.33，1 号 IoU -0.0004，58 号 +0.0298。0、19、37、78 号与本次改动前的 restall 共 16 张逐像素相同。见 reach2-cmp.jpg。58 号后发仍偏高，缺失上装的替代领口仍与实机不同。

### P1、P2 头饰接触和编发

- IndependentFrame.cpp 和 Independent.hlsl 单独计算头饰对发束的投影。crest1 10 张 SSIM 0.59369、MAE 18.7288、IoU 0.83462，含上臂修复，相对 studio 有 7 张 SSIM 轻微下降。probe1 额外输出发片厚度与投影用于开发检查。
- IndependentMaterial、IndependentTexture 读取发片材质的 Bayer 开关、厚度和各向异性参数。bayer1 至 3 改用有序透射和发束内层遮挡，辨识发片边缘，2、3 号编发局部层次有改善，发梢过暗且与原光照存在差距。IndependentFitting 和 IndependentCharacter 按槽对头圈施加刚性变换，检测发丝接触后沿枕骨上提，服饰毛领沿颈背校正。补充 Standalone.cpp 接触及材质检查。
- royal1 通过编译与 standalone。11 张 44 视角相对 studio，SSIM 0.53316 → 0.53073，MAE 22.12712 → 22.03298，IoU 0.85542 → 0.85383。9 张 SSIM 下降，3 号 -0.0274，2 号 -0.0152。两张背部冠沿被头发遮挡的现象消除，2 号毛领偏蓝，3 号后发偏暗。9 号宽檐帽位置稳定，52、53 号多层头饰 IoU 提升 0.003。见 royal1-back.jpg、royal1-face.jpg、royal1-extra.jpg。继续检查法线、高光、接触与发丝层次。

### P1、P2 四肢站姿、腰线与服装采样

- 60 张全身参考对应的独立可见表面按骨骼名称检查。腰带与上腿普遍高约 3 至 4 像素，手腕位置受袖口和身高影响。静态核对本机参数通道，腰线高度作用于第一腰椎附近，脚踝和膝盖应独立。参考图与光流只用于诊断。
- Independent.hlsl 减少外衣的漫反射、法线、表面图过量降采样，保留 13 号腰包小图和缝线。thread1 14 卡相对 studio，SSIM 0.55931 → 0.55726，MAE 20.3343 → 20.3834，IoU 0.80680 → 0.80686。细节增加，腰线与参考错位仍影响分数，见 thread1-top.jpg。
- IndependentProportions.h 与 CharacterRuntime.cpp 统一自然站姿髋部下沉、膝盖衰减、手腕及前臂位置。stance1 腰线极值测试未通过，改用已有受限通道，未变动测试阈值。stance2 Release、独立库通过，男女 175 项滑杆无警报，内置女、男及外部男卡 12 图通过。相对 thread1 的 14 卡 56 视角，SSIM +0.00364 至 0.56090，MAE -0.15630 至 20.22706，IoU -0.00015 至 0.80671。12 卡改善，27 号基本不变，65 号下降 0.0003。见 postureA.jpg，下一步处理指尖和手套。

### P1 手指蒙皮、半指手套和真实挂点

- IndependentHands.cpp、IndependentRig、IndependentCharacter、IndependentWearable 和 CharacterRuntime 根据基础模型的左右关节导向建立 30 根可独立变换的指骨，按指节线路分配皮肤和手套权重。模型数据缺少完整导向时保留腕部绑定。IndependentOrnament 将独立指环固定在实际手指上并校正模型轴向，缺失第三方模型仍保留诊断。Standalone 检查双手层次、权重、挥手位移、恢复和 90° 旋转时的指环轴向。
- digits2 强制共用指弯导致 9 号待机相交面积由 2.60% 升至 7.44%，13 号由 1.76% 升至 2.73%。IndependentFitting 从手腕附近的皮肤插值权重，并在平滑衣片后预留手掌厚度，digits4 按最后一节方向重新定位指尖，两个数值降至 1.08% 与 0.35%。测试使用实际相交的整块三角形面积，不能视为穿出像素比例。MakerMotionChecks 按每个相交三角形首先命中的皮肤主骨骼归类。66 号待机 11.52% 仍相交，实测均在上下臂，7 号还有肩膀和衣片挡住的躯干接触。
- Release 专项通过，9 卡 × 7 姿势复位漂移为零。digits1 → digits4 同机位 36 视角 SSIM 0.55602 → 0.55624、MAE 22.45211 → 22.43693、轮廓 IoU 0.80879 → 0.80861，4 卡均分下降。近景 dig3-hand.jpg、dig3-back.jpg、dig3-wave.jpg 与 dig4-hand.jpg 可查，半指手套保留原设计露出的两指，拇指和中指局部仍有几何接触。下一步处理上臂和护甲。
- added6 以本机单独导入的配套包复测 23 卡 92 角度，SSIM 0.558088、最低 0.304434、MAE 21.46575、轮廓 IoU 0.79422，0/92，10 卡相对 added5 退化。k161 9 卡 36 角度 0.554393、19.26732、0.82570，相对 pig3k 有 4 卡下降，0/36。另核查 3172 份本机清单及 1013 份角色配套，含迁移声明 93 份，剩余四个缺失 GUID 没有精确声明或迁移。sjjpl.acs.ear.pack 不等于 sjjpl.acs.001，未混用。同一资产可由用户单独补入私人库，发行包不带这些文件。

### gesture 全量复查与发片的两种覆盖方式

- digits4 全量结果在 gesture-report/REPORT.md、report.json 和 gallery.html。原随卡 79 张、1013 条 MOD 和纯 PNG 79 张各有 316 个非空角度。随卡 SSIM 0.605332、最低 0.293644（16 背）、MAE 18.34984、IoU 0.814868。相对初始 78 卡均分下降。原口径 30 卡缺引用、6 卡 13 个模型未匹配，并集为 33 卡。151 处材质不全、237 处替代、41 处未显示。部件误差和各组数字见同目录明细。27、28 号实机参考无头发，保留独立发型，未把这两卡从统计中删除。
- IndependentTexture、IndependentMaterial、Independent.hlsl、EditSchema 和 IndependentPbrBake 让原发片按卡片选择有序覆盖或固定裁切。连续 Alpha 交给外部材质，屏幕抖动不写入导出贴图。仅在开发时离线核对两种着色方式的输入与采样，运行时不查游戏。Standalone 与 ModelExportChecks 两项通过，含 WARP 透明度回读。lattice1 出现稀疏刘海，lattice2 多次散射过亮，lattice3 与 lattice4 按足迹补偿并辨别灰度遮罩。对照图见 ord2k.jpg、ord3k-f.jpg、ord4k-f.jpg。
- lattice4k 与 added6 同输入 9 卡 36 视角，SSIM 0.55439 → 0.55599、MAE 19.2673 → 19.3783、IoU 0.82570 → 0.82620。34、35 号银灰发束改善，6 卡下降。原随卡 wisps 12 卡 48 视角相对 gesture，0.58943 → 0.58724、18.90135 → 19.00615、0.81967 → 0.82456，7 卡下降。25、46、54 号仍需检查发缝、鬓角和透射。

### 耳廓、耳垂与佩戴位置

- IndependentChannels、IndependentMorph、IndependentCharacter、IndependentRig、IndependentWearable 分开耳廓贴合、耳尖和耳垂形变。修正 54、55 号通道错误影响颈部的问题，耳钩按形变后的耳垂加权定位，耳机保留耳道中心。Standalone 验证左右耳垂和耳饰方向。新增手指骨骼后 SliderResponse 的固定关节下标失效，已改用骨骼名分区并保留未知关节报错。男女 175 个通道均通过，含耳尖和耳垂方向检查，内置男女和另 1 张男卡 12 张图均非空。
- auricle0 与 auricle3 的 pin 组 14 卡 56 角度 SSIM 0.59037 → 0.59034、MAE 18.24780 → 18.24905、轮廓 IoU 0.83546 → 0.83630，9 卡均分下降。ear-final.jpg 可见 52 号束发不再遮掉整只耳朵，15 号头戴设备仍有偏差，74 号长耳耳坠要继续对齐。

### 下颌连续形变和颈前阴影

- IndependentChannels、IndependentCharacter 和 IndependentFitting 分离下颌的升降、倾斜、底缘和颏尖宽高，预览及导出共用同一区域。根据独立图集处理鼻尖、人中、唇弓和下颌弧线。原第 6 项在女头上峰值约 0.008，几乎只牵动两侧。第 8 项主要改变脸宽。旧网格第 9、11 项的原始位移完全相同。已用中性坐标定义相互独立的连续方向。Standalone 新增窄脸组合校验。mandible8 扫描发现底缘方向相反，mandible9 恢复向上并加入回归断言。Release 专项与男女 175 项滑杆通过，无交叉重合警告。近景 mdbl1-q.jpg、mdbl5-q.jpg、mdbl6-q.jpg 分别出现收尖、加长和局部折角，均未采用。
- Independent.hlsl 合并了颏下与颈前原先叠加的几层阴影。使用几何法线、实际顶光遮挡和局部距离控制接触带。day-q2.jpg、day-f2.jpg 为相同模型改变光照的结果。profile0 → mandible9 → daylight2 的 18 张 72 幅随卡样本平均 SSIM 0.53346 → 0.53346 → 0.53422、MAE 21.05233 → 21.06872 → 20.93676、轮廓 IoU 0.85334 → 0.85346 → 0.85348。相对 profile0，0、19、38、64、74 号下降。74 号不再有原先尖突的大折角，颏尖还稍宽，颈部、领口和妆面仍需改善。52 号 MAE 下降 0.8164。内置男女和外部男卡三组 12 幅非空。

### 发片透光与额前空隙

- IndependentFrame、Independent.hlsl 将厚度和染料吸光沿光线分别分成四层，只在有抖动或裁切发束的硬件路径增加约 6.1 MiB。材质本身不需要在皮肤着色时保持绑定。lit1 和 lit2 改动了发束整体反射，54、58 号出现大块亮条，已撤回。lit3 只加投影，66 号刘海过黑。lit4 在近距离保留发梢透明区。对比 lit3-front.jpg、lit4-front.jpg，41 号额头固定小区间绿色通道超过 134 的点数 1390 → 77（参考 28），66 号 2583 → 1114（参考 1445），16 号 1525 → 352（参考 76）。这是局部残留亮点计数，未改变正式回归算法。
- lit0k → lit4k 私人库 9 张 k161 四视角 SSIM 0.55693 → 0.55770、MAE 19.18081 → 19.15420、轮廓 IoU 0.82753 → 0.82734，0/36，卡均分无超过 0.000001 的下降。glints 组原随卡 12 张 48 角度 0.59045 → 0.59048、19.17565 → 19.18596、0.84294 → 0.84290，13、25、54 号下降。Release 独立库和模型导出 2/2 通过。后续仍需减少规则点阵，修正深色发束层次与 54 号的刘海底色。

### 半透明冰冠与晶体饰品

- IndependentMaterial、IndependentTexture、Independent.hlsl 对半透明薄片按法线、分区金属度和表面反射着色，分开透光、背光与透射强度。适配配饰的 MaterialEditor 参数。34 与 35 号共用一个冰冠，前者还将透射强度改成 5，旧值被截到 2，原卡的关闭透光也未应用。修复后能看到两种透光效果，冰冠前片不再完全没入头发，但冠面还有穿插、局部色偏。晶体饰品改善了切面和包边，低光泽的背饰保留原有反射。见 ice1-f.jpg、ice2-both.jpg、ice3-f.jpg、ice3-g.jpg。
- 独立库和模型导出检查 2/2 通过。lit4k → ice1k → ice3k 的 9 张 k161 共 36 视角 SSIM 0.55770 → 0.55344 → 0.55682、MAE 19.1542 → 19.2776 → 19.1961、轮廓 IoU 0.82734 → 0.82438 → 0.82647。严格通过 0/36。相对 lit4k，34、35、52、53 号下降，其他 5 张不变。保留恢复的材质层次，后续检查冠面遮挡、宝石与冠框的几何对齐。
- 16 号 k161 f40 的 _OcclusionMap 指向当前文件，FileId 为 0，PathId 为 8062059917151525658。文件对象表共 4969 项，无该项，唯一外部文件也不在此引用中。影响的是小发饰 polySurface50 的 top 材质，另外两组发束的 hair_d2、法线和染色都能读取。下一步对缺少遮蔽的附属件提供网格遮蔽，同时保留原图缺失的诊断。

### 缺失遮蔽图的可见替代

- Geometry/StrandOcclusion 从 Rendering 移入 Scene，原双面发片计算保留，新增沿顶点法线半球的七方向遮蔽。IndependentTexture、IndependentCharacter、IndependentOcclusion 根据真实子网格、UV、法线生成线性环境遮蔽通道，保留原有染色、金属、光泽与透明度。共享材质不共享重建结果。预览及导出的贴图来自同一通道，界面和诊断仍列原件缺失和替代来源。支持取消，限制单角色顶点、纹理、图元和投影次数。卡内已有有效遮蔽覆盖图时优先原图。仅有可选空槽时不报错。
- Release 编译后独立库、渲染和模型导出检查 3/3 通过，涵盖背向和朝外面、无效 UV、错误索引、提供原图、取消及共享分区。ambient0 → ambient1 六张原随卡覆盖全部 19 个缺遮蔽引用。24 角度 SSIM 0.49335 → 0.49337、MAE 20.84566 → 20.84666、IoU 0.85278，6、70 号略降，18 号改善。实图 ambient1-back.jpg，差异局限于衣褶表面。私人库 9 张 k161 使用独立遮蔽后 0.55682、19.1960、0.82647，无超过 0.000001 的下降。f40 的 top.meshAO 为 256²，实际遮挡很弱，不能视作原图。下一步检查双层衣物细节参数未被采用的问题。

### 双层织纹与卡内材质覆盖

- IndependentCloth、IndependentTexture、IndependentCharacter 和 SceneTypes 在材质装配时解析主次细节层与遮罩，区分材质的 R 金属、G 高度、B 光泽和灰度、法线等通道。对有独立平铺向量的材质使用 _DetailUV、_DetailUV2 和 _DetailTilingOffset。MaterialEditor 依角色槽位及完整材质名读取贴图、平铺、旋转、金属、光泽及遮蔽。无来源的属性不计成功。IndependentMaterial、Independent.hlsl 和 IndependentPbrBake 共用凹凸、光泽、遮蔽和金属响应，MakerRender 和 TrialSceneCache 保留两层参数。
- 30 号两层覆盖图均为 512²。首版 grain1 出现采样颗粒，grain2 在解码时生成 10 级线性数据纹理。配饰的第二法线与底色指向同一对象，跳过并诊断，成功数修正为 19/26。灰度织纹的明暗改用纹理均值为中心，避免整件衣服随灰度基底偏色。有效材质编辑由 315/983 增至 406/983。3/3 Release 测试覆盖双层通道、槽位隔离、损坏回退、外部指针、镜像、遮罩和 WARP 导出像素。
- thread0 → grain1 → grain2，21 卡 84 视角的 SSIM 为 0.57741 → 0.57647 → 0.57736，MAE 18.4597 → 18.5341 → 18.4547，轮廓 IoU 0.80621 → 0.80666 → 0.80645。8 张较对照下降，9 号降幅最大约 0.0012。代表图 grain1-jacket.jpg、grain2-panel.jpg。9 张补齐 k161 的独立库 SSIM 0.55683、MAE 19.19652，严格通过 0/36。下一步处理 41 号 RMA 材质的光泽与法线、16 号暗色裙摆和亮边。

### 布料的粗糙度、金属度与遮蔽通道（coat3）

- 改动 IndependentTexture.cpp、IndependentCloth.cpp、IndependentMaterial.cpp、Independent.hlsl、ModelExportChecks.cpp。按材质属性读取 MetallicRoughMap 的 R 粗糙度、G 金属度和 B 遮蔽，A 破损遮罩不再误作粗糙度。支持 _NormalStrength 和细节法线专用旋转参数。丝线的镜面反射随主灯、视线和法线变化，亮色混纺衣物增加有色面光反射。尚未模拟破损。
- 编译器首次发现保留字冲突，改名后重编通过，独立库、渲染和导出检查 3/3，包含 WARP 逐像素烘焙测试。原包 13 张 52 图 coat0 → coat3，SSIM 0.61164 → 0.61165，最低 0.29338 → 0.30764，MAE 17.0896 → 16.9593，轮廓 IoU 0.80684 → 0.80878。11 张不变，16 号改善，41 号 SSIM 下降 0.0021，MAE 下降 0.3176。严格通过 0/52。
- 单独补包的 9 张 k161 共 36 图 grain2k → coat3k，SSIM 0.55683 → 0.55687，最低 0.30529 → 0.31983，MAE 19.1965 → 19.0087，IoU 0.82647 → 0.82930。严格通过 0/36。对照图 coat2-silk.jpg、coat3-stretch.jpg。41 号正面衣物掩模亮度标准差由 31.5 到 38.3，参考 41.4。深色裙装褶皱的分布和细纹仍不同，需要继续处理衣物姿态和表面响应。

### 发束骨链与肩背支撑（twist3，本轮最后一次改动）

- 在 Character/IndependentDrape、IndependentDrapeBatch、IndependentLocks、IndependentWearable、IndependentDynamics、IndependentCharacter、Animation/IndependentSprings 与 Runtime/HairSupport、CharacterRuntime 接入 MOD 的发束层级。按原始权重绑定发束，在独立骨架中沿弧长分配阻尼摆响应。处理不同材质的同一发片、禁用子束、排除节点、noShake 和局部骨骼调整。遇到超出骨骼上限等情况仍使用分区动作。
- 从当前姿势的身体网格重建后颈、背部及肩臂支撑面。用三轮蒙皮权重分配修正量，预览重新定位时以绑定姿势为起点，静态展示姿势不施加碰撞修正。Creation/MakerMotionChecks.h 对比关闭单根骨骼的平移及旋转后的实际顶点位移。新增 Standalone.cpp 合成测试覆盖跨层接缝、重绑定、角色平移、禁用和越过支撑区，独立库、渲染和模型导出测试 3/3。
- 在相同 12 张原包和 9 张本机补齐 k161 的卡上检查 7 个时刻。twist0 分区、twist1 分束、twist2 单骨支撑、twist3 混合权重支撑，转头时各卡发生身体相交的发片面积占比平均 0.3717%、0.6048%、0.1810%、0.0758%。待机 0.2672% 降到 0.0215%，另一侧转头 0.2041% 降到 0.0247%，静态展示保持 0.2059%。各次复位最大顶点漂移均为零。此检查按相交三角形面积统计，与真实穿入的体积和完整衣料碰撞不同。
- 21 张卡的 523 个发束驱动中有 520 个在转头采样点产生可测顶点位移。转头时 25 号右上臂、78 号肩部仍有相交，部分前束离胸较远。结果在 hair-motion.json、twist3-yaw.jpg 和 twist3yaw-k.jpg，下一步复查摆动时的发根约束、衣物表面及急转时的发尾长度变化。

### 本轮收尾与交付（final，2026-12-16）

- 按用户要求停在本轮，后续开发项暂存。相对起点的 [文件清单](../artifacts/card-parity/dev-1215-2250/final-source-list.md) 同时列出新增、修改和移动前的路径，未提交。下列交付链接均指向本机工作目录。未发布版本。
- [便携 ZIP](../artifacts/card-parity/dev-1215-2250/portable-final/HS2Manager-1.6.1-cpp-win-x64.zip) 共 72,302,775 字节，SHA-256 为 `46c7c65d9eff17b11d72ea2d72245c401cfab3ac8de0a3dd363b82a69b5fc4f0`。解压后运行 HS2Manager.exe。逐一检查了 222 个归档文件，69 个原生 PE 通过导入检查，没有夹带游戏包、k161、测试数据或游戏插件。回归渲染器与便携包渲染器只有两个 PE 时间戳不同，代码段和所用资源一致。
- Release CTest 22/22、Python 66/66、全新资料库以及单例转发等 WinUI 8/8 通过。独立库测试含空库创建、编辑保存、资源校验、工程、导入及回读。软件渲染 [内置男女卡 8 图](../artifacts/card-parity/dev-1215-2250/warp-final-frames.jpg) 通过。外部男卡曾在 daylight2-gender 单测，未计入 79 张女卡评分。没有独立的未拟合新卡和对应实机参照，也未在全新无游戏 Windows 系统复现，测试机隔离了运行路径与数据目录。
- 重新核准全部 79 张 PNG、1,013 条随卡记录、316 张参考与固定相机。两组各 316/316 非空，结构告警均为零。原包未解析 79 条涉及 30 卡，未匹配模型 13 个涉及 6 卡，两项并集由 37 张降为 33 张。151 条材质不全涉及 42 卡，替代 237 个槽位引用，未显示 41 条，主动隐藏零。纯 PNG 缺引用 1,541 条、未匹配模型 15 个、替代 557 条。几项统计可能重叠。
- [完整报告及 37 张逐项诊断](../artifacts/card-parity/dev-1215-2250/final-report/REPORT.md) 和 [79 张前后及四列对照](../artifacts/card-parity/dev-1215-2250/final-report/gallery.html#c0) 含 158 张图。已复查随卡组所有 79 张的四视角彩色图。27、28 的替代发型，39 的红裙材质，58 的后发和颈饰，64、65 的短发和裙层，以及 67 的服装遮挡，共 7 张列为严重显示差异。20、59、73、76 的独立通道告警经看图有可见头发或衣物，不据此推断全部资源完整。
- 原包四个视角各 0/79。平均 SSIM 0.628966 → 0.603760，最低 0.318949 → 0.307641（16 号背面），通道 MAE 16.9209 → 18.3823，轮廓 IoU 0.815468 → 0.816534。四视角平均 SSIM 下降 79 张，MAE 增加 70 张，IoU 下降 34 张。当前未发现资源问题的 19 张平均 SSIM 0.622308，有缺件、材质或适配问题的 60 张为 0.597887。与目标仍有较大差距。
- 毛发的平均损失从 0.095845 增到 0.116238，服装从 0.096673 增到 0.101174。参考本身缺发的 27、28 号加上替代发型后差异尤其大，其他样本也在退化。保留所有样本、原阈值和参考图。按单一变量回查发丝表面、五官形变、光照、染色和肩颈姿态是后续第一项。随后核对 13 个未匹配槽、实际缺失的贴图、裙层和跨姿态碰撞，补充未参与调试的男女卡及参考。
- 另补组 23 张单独渲染，和同版本原包相比 SSIM 0.565649 → 0.556763，13 张提高，组平均值下降。该组的 9 张 k161 共 36 图，SSIM 0.551884 → 0.556438，MAE 19.4485 → 19.0506，IoU 0.827086 → 0.828710，0/36 严格通过。加载 6 种原发型，8 张完整，16 号 f40 原 top 材质缺遮蔽贴图，保留诊断并计算近似。配套包保留在本机独立库中，不加入程序包。
- 最终 WinUI 进程内连开 9 张 k161，文件名、相机命令、原配和替代计数、装载模块及原卡校验通过。采样私有内存峰值 2,666 MiB，退出无临时预览残留。9 份 FBX 重开 259 个网格，资源选择与预览一致，628 个文件哈希有效，仍保留 18 条源资源问题。见 [本机 k161 对照](../artifacts/card-parity/dev-1215-2250/final-k161-face.jpg)、[导出检查](../artifacts/card-parity/dev-1215-2250/final-extra-exports/results.json) 及 [动作原始数据](../artifacts/card-parity/dev-1215-2250/hair-motion.json)。

## 12 月 16 日独立版复测，基于 a979a4c

[报告和未解决项](../artifacts/card-parity/round-1216-a979/release/REPORT.md) · [离线逐卡对照](../artifacts/card-parity/round-1216-a979/release/gallery.html) · [便携 ZIP](../artifacts/card-parity/round-1216-a979/release/portable/HS2Manager-1.6.1-cpp-win-x64.zip) · [复测工具](../artifacts/card-parity/round-1216-a979/release/StandaloneCheck-win-x64.zip)

- 原机位下随卡 79 张 SSIM 0.603760 → 0.604258，MAE 18.3823 → 18.3118，轮廓 IoU 0.816534 → 0.817183。固定 19 张 0.622308 → 0.622391，尚未恢复 0.622533。纯 PNG 79 张 0.485391 → 0.485309，另补 23 张 0.556763 → 0.556946。各组 316、316、92 个视角全部非空，严格通过均为零。与 12 月 15 日相比仍有 78 张随卡下降，发型损失增加最多。
- 按相对偏航调整发束支撑，限制根部传播。21 张七姿态转头时的相交发片面积比例均值由 0.07578% 降为 0.04511%，待机由 0.02151% 降为 0.01731%，复位漂移为零。78 抬手略退步，25 转头仍碰右上臂。还需验证发根、侧发与衣领的连续运动。
- 依据发片纹理通道与方向处理配饰内发束，保持金属框的裁切及着色。共享主图仍缺 100 项，重建保留诊断。39 的槽位和材质匹配后接收 12/24 项，第二层细节编辑仅在有效贴图存在时接收。65 外裙和 67 运动上衣仍有几何差距。新增按卡保存和撤销配饰槽指定，6 卡 13 槽无可靠来源仍保持未匹配。
- 新跑 Release CTest 22/22、Python 66/66、WinUI 10 个会话、WARP 8 图、男女滑杆 175 项和 20 份 FBX 结构与资源回读。六张额外男女卡没有成对参考。用隔离副本验证过发布包，未在未装游戏的全新系统做系统级读取跟踪。复测工具入口为 tests/ui/Test-StandaloneZip.ps1，可另行携带测试目录与原 ZIP。

## 12 月 16 日独立版交付复测

[逐卡对照](../artifacts/card-parity/dev-1216-delivery/index.html) · [报告](../artifacts/card-parity/dev-1216-delivery/REPORT.md) · [下降项](../artifacts/card-parity/dev-1216-delivery/declines.csv) · [按卡设置说明](../artifacts/card-parity/dev-1216-delivery/使用说明.md)

- 基于 a979a4c 后 29 个文件的复核快照继续开发。配饰来源按显式枚举区分，指定和撤销只影响本卡资料库记录。6 张卡的 13 个槽位通过 WinUI 指定、重启和撤销测试。24 张撤销图与指定前逐字节相同。78 号第 7 槽未命名，原卡无对应 GUID 映射。
- “替代服装与鞋跟校正”支持单卡覆盖与重置。有效清单高度含零时优先，缺少清单时保留原鞋位置。缺少两者时才应用可选校正，否则以平底预览。开关鞋履会重算根位置和取景。固定相机实验、手动高度与自动取景分开统计。
- 对照 round-1216-a979/release，79 张纯 PNG 的 SSIM 从 0.485309 到 0.486480，79 张随卡从 0.604258 到 0.604408，另补 23 张从 0.556946 到 0.556865。纯 PNG 的可见衣鞋组合从 16 增至 28，最多重复从 30 降至 14。仍有 17、8、3 张分组下降。固定 724 张图均未达到严格复刻阈值。
- 21 张七动作采样中，转头发片相交面积均值从 0.045112% 降到 0.019943%，待机 0.017312%，复位漂移为零。仍需处理 78 号反向转头、58 号后发、39 号虹膜及金纹、65 和 67 号衣片遮挡。23、30、25、78 号随卡静态四视角保持一致。
- 交付 Release 通过 CTest 22 项、Python 66 项、WinUI ZIP 测试、175 项滑杆与 WARP 8 图。20 份 FBX 通过几何回读，10 份材质不完整。新第三方男女卡和从未安装游戏的 Windows 文件跟踪待补。已有男女卡编辑回读只计功能验证。

## 12 月 16 日 19 时独立预览复测

[完整报告](../artifacts/card-parity/ind-1216-1906/REPORT.md) · [四视角对照](../artifacts/card-parity/ind-1216-1906/index.html) · [全部下降视角](../artifacts/card-parity/ind-1216-1906/views-down.csv) · [复测工具说明](../tests/ui/StandaloneCheck.md)

- 从 main 的 c2b08c4 继续，上次交付记录的 42 个文件在开工时均与清单一致。固定基线采用 dev-1216-delivery。纯 PNG 79 张 SSIM 0.486480 → 0.487292，随卡 79 张 0.604408 → 0.604161，另补 23 张 0.556865 → 0.556080。724 个固定视角均非空，严格通过为零。单独检查的 720p 自动全身图 543 张均未触边，181 张自动脸图有 34 张发丝或配饰碰顶。
- 靴筒判断结合双腿可见性、踝部边界、鞋袜分色和长裤遮挡。原来 11 张自动长靴保留 65 号一张，1 号漏判。皮鞋、运动鞋、高帮鞋和长靴在高度 0 与 0.75 时分别保留鞋型。大幅抬升由厚底近似。清单显式零仍优先，隐藏鞋履会撤销抬升。预览诊断显示选择、模型、来源与回退依据。
- 领口、袖口、短裙、染色和侧发采用可用的封面与裁片线索。无鞋组合从 14 增至 17，前三组仍占 52/79。含鞋从 28 增至 29，前三组占 29/79。39 号有 1872/2828 个共用眼区像素发生变化，金纹和衣片覆盖仍待改进。58 号后发高光使随卡均分下降 0.018447，需对发结与侧发重新分区。
- 配饰 6 卡 13 槽重新指定、撤销及副本隔离通过。24 张撤销图和 16 张高度复位图与同构建初始图一致。21 卡七状态的相交比例和上一版相同，复位漂移为零。CTest 22 项、Python 66 项、WARP 8 图、滑杆 175 项通过。20 份 FBX 几何回读成功，10 份材质不完整。用解压包在本机隔离测试 10 个窗口会话，另用验证工具和已知样本复测 14 个会话。新第三方男女卡盲测和从未安装游戏的 Windows 全路径追踪待补。

## 12 月 16 日 20 时独立预览复测

[报告](../artifacts/card-parity/ind-1216-2025-404v/REPORT.md) · [离线图册](../artifacts/card-parity/ind-1216-2025-404v/index.html) · [下降视角](../artifacts/card-parity/ind-1216-2025-404v/drops.html)

- 代码从 2fbfcef 继续，固定对照采用 ind-1216-1906。纯 PNG 79 张 SSIM 从 0.487292 升至 0.488482，随卡 79 张从 0.604161 升至 0.604322，固定无缺口 19 张从 0.622356 降至 0.622217。沿用历史素材副本的 23 张仅用于兼容性检查。724 个固定视角均非空，严格通过为零。自动机位另测 724 张。
- 独立资料库单独保存普通 PNG，人物卡可在没有游戏和 MOD 时编辑另存并重开。缺件时可单独指定长裤、及踝长裙或 A 字短裙。选择保存在对应的资料库副本中，恢复“跟随服装”可撤销。封面分区取色，保留卡内有色面料和独立饰纹。
- 移除横向遮罩上的新增发丝反射，保留其他着色。高鞋跟超出足弓范围的部分生成单独底台。按脚测量鞋底和踝部相交，修正部分原鞋离地。裁切封面、细带鞋、深色上衣、原鞋异常高度、多层材质与金纹仍需改进。
- 本次仅做无界面验证。CTest 22 项、Python 66 项通过，发布脚本 47 项通过，2 项会调用启动脚本，按仓库要求跳过。用解压后的命令行和原生服务核验导入、编辑、重开及原件哈希。干净 Windows 与新第三方男女卡盲测待验证。
