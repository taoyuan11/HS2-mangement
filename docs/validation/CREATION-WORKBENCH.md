# 角色卡与 Mod 创作工作台验收

日期：2026-11-12。实现为 C++20／WinUI 3 原生创作服务及桌面工作台。

## 已执行的检查

| 检查 | 结果与范围 |
| --- | --- |
| 构建与基础回归 | 发布构建通过；CTest 20/20，其中创作模块 135 项断言。涵盖网格、UV、蒙皮、形变、绘制、保存恢复、资源复制、安装事务及既有序列化／渲染／导出／生命周期检查 |
| 原生创作端到端 | 默认男女各一工程，配饰、曲线动态发型、独立半脱服装和脸／身体／服装覆盖；保存重开、PNG／zipmod／依赖包导出、稳定 GUID 更新、素材编号保持、过期任务拒绝及取消保留成品通过 |
| 安装恢复 | 独立副本安装、同内容跳过、同 GUID 更新备份、异源冲突、外部修改保护、日志恢复及回退通过；本轮实际安装均已回退 |
| 真实游戏 | 男女各 6 项，共 12/12 通过。配饰加载；发型蒙皮、动态链与体型变化；服装独立半脱、三种穿脱状态、遮罩与体型变化；三类 Overlay；所有案例检查表情变化 |
| 桌面交互 | 从入口创建并保存配饰、曲线发片、身体表面服装及独立半脱网格、三类覆盖；二维／三维笔画和撤销；骨骼新增及撤销；姿态适配；面拾取、G 移动及整次拖动撤销；已有覆盖时的网格 UV 拾取、拖动和一次撤销恢复；100%／150% 缩放、1100×700／1480×920 逻辑窗口和深浅主题已实际操作；工程重开后通过目录输入成功导出 zipmod 和当前封面 PNG |
| 发布载荷 | 73 个原生 PE 文件审计通过；无 CLR、Unity 引擎或游戏角色资源载荷；创作视图及说明随包提供 |

原生结果与游戏结果分别保留。原生验收记录中的 `game_validation: not_run` 表示该程序自身没有启动游戏；随后执行的真实游戏结果以独立 `game-result.json` 为准。

## 复现步骤

先运行 `scripts/build/Build-Cpp.ps1`。在 PowerShell 中将 `$build` 指向构建目录，`$game` 指向游戏目录，`$work` 指向游戏目录之外的新验收目录。首次准备副本时需要足够空间复制游戏运行文件。原游戏目录只用于读取。

```powershell
$tools = "$build/modules/src/HS2Manager.NativeCreation/Release"
$runtime = "$build/bin/Release"
$report = "$work/output/acceptance.json"
$sandbox = "$work/game"
& "$tools/hs2_creation_acceptance.exe" $game "$work/data" $runtime "$work/output"
if ($LASTEXITCODE) { throw '原生构建验收失败' }
python tests/creation/Prepare-GameSandbox.py --game $game --sandbox $sandbox --report $report
if ($LASTEXITCODE) { throw '准备游戏副本失败' }
$install = "$tools/hs2_creation_install_acceptance.exe"
& $install install $sandbox "$work/data" $runtime $report "$work/installation"
if ($LASTEXITCODE) { throw '副本安装验收失败' }
try {
    ./tests/creation/Test-GameAssets.ps1 -Game $game -Sandbox $sandbox -Runner "$tools/hs2_creation_tool_runner.exe"
}
finally {
    & $install rollback $sandbox "$work/data" $runtime $report "$work/installation"
    if ($LASTEXITCODE) { throw '副本回退失败' }
}
```

当前游戏验收脚本将逐项结果写入副本的 `creation-test-result.json`。下方保留历史验收记录中的文件位置。

## 证据位置

- 原生结果：`artifacts/creation-acceptance/fd7a345944454ed1b7b502f562ad196f/Output/acceptance.json`
- 游戏结果及截图：同一验收目录下的 `game-result.json` 和游戏截图
- 安装／回退：同一验收目录下的 `Installation/`
- 发布构建：`artifacts/creation-publish-delivery.log`
- WinUI 启动／退出：`artifacts/creation-winui-final.log`
- 界面导出实物：`artifacts/creation-ui-output/`

## 修复后复测

真实游戏首次暴露的第三方身体附加骨骼缺失，已通过区分共享骨架与附加骨架、打包附加层级和扫描资源脚本依赖修复。最终女性服装蒙皮、男女动态发型均通过。

界面检查修复了曲线多行输入、面／边选区顶点解析、独立半脱同名网格的权重转移，以及保存反馈。首次取景改为完整人物参考；贴图列表提供“网格 UV（无绘制贴图）”，可在已有覆盖贴图时继续编辑素材 UV。导出支持直接输入目录，并明确报告依赖不完整状态。

交付版再次实际重开工程，验证 UV 拾取、G 拖动、画布边界裁剪和一次撤销恢复保存状态；正常关闭后确认进程退出。此次修改仅涉及 UV 显示裁剪，原生构建与游戏成品逻辑保持为已验收版本。

检查期间出现过测试盘容量不足，原子保存明确报错；保留工程后释放本次任务的重复产物空间，后续保存及构建成功。Windows 文件选择器宿主在自动化测试中失去响应，该次界面导出未记为通过；新增的导出目录输入流程已实际完成 zipmod 和 PNG 导出，成品与界面报告路径一致。

真实游戏只在带独立副本标记的 `artifacts/native-assets/game` 中运行；原游戏目录用于读取。显示缩放测试结束后已恢复原先的 100%。

最终交付目录：`artifacts/release/HS2Manager-creation-20261112-delivery`，同名 `.zip` 为便携压缩包。本轮启动的构建、测试、游戏副本和界面进程均已退出；预先运行的用户游戏进程保持不变。
