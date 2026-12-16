#requires -Version 7.2
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Game,
    [Parameter(Mandatory)][string]$Card,
    [Parameter(Mandatory)][string]$Sandbox,
    [Parameter(Mandatory)][string]$Output,
    [Parameter(Mandatory)][string]$Runner,
    [Parameter(Mandatory)][string]$Compiler,
    [ValidateSet(720, 1080, 2160)][int]$Height = 2160,
    [string]$Cameras = '',
    [string]$CardPackage = '',
    [switch]$SkinnedAccessories,
    [switch]$PortraitOnly,
    [switch]$RepeatViews,
    [switch]$ContinuousViews = $true,
    [string]$Python = 'python'
)
$ErrorActionPreference = 'Stop'
$Game = (Resolve-Path -LiteralPath $Game).ProviderPath
$Card = (Resolve-Path -LiteralPath $Card).ProviderPath
$Runner = (Resolve-Path -LiteralPath $Runner).ProviderPath
if ([IO.Path]::GetFileName($Runner) -ne 'hs2_creation_tool_runner.exe') {
    throw '参考采集必须由 hs2_creation_tool_runner.exe 以批处理模式运行。'
}
$Sandbox = [IO.Path]::GetFullPath($Sandbox)
$Output = [IO.Path]::GetFullPath($Output)
if ((Test-Path -LiteralPath $Sandbox) -or (Test-Path -LiteralPath $Output)) {
    throw '请指定两个尚不存在的新目录。'
}
foreach ($left in @($Sandbox, $Output, $Game)) {
    foreach ($right in @($Sandbox, $Output, $Game)) {
        if ($left -ne $right -and $left.StartsWith($right.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase)) {
            throw '游戏、临时副本和输出目录不能相互包含。'
        }
    }
}
if ($Sandbox -eq $Output) { throw '不能在测试副本内保存结果。' }
if (($SkinnedAccessories -or $PortraitOnly) -and !$CardPackage) { throw '请指定随卡 MOD 所在的独立角色包目录。' }
if ($PortraitOnly -and $Cameras) { throw '头像对照使用四个固定的头部机位，不能指定其他相机。' }
if ($SkinnedAccessories -and !(Test-Path -LiteralPath "$Game/BepInEx/plugins/HS2_Hooah.dll" -PathType Leaf)) {
    throw '实机缺少蒙皮饰品所需的 HS2_Hooah.dll。'
}
if ($Cameras) { $Cameras = (Resolve-Path -LiteralPath $Cameras).ProviderPath }
if ($CardPackage) {
    $CardPackage = (Resolve-Path -LiteralPath $CardPackage).ProviderPath
    $mods = Join-Path $CardPackage 'mods'
    if (!$Card.StartsWith($CardPackage.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase) -or
        !(Test-Path -LiteralPath $mods -PathType Container) -or
        (Test-Path -LiteralPath "$CardPackage/HoneySelect2.exe") -or
        (Test-Path -LiteralPath "$CardPackage/abdata") -or
        ((Get-Item -LiteralPath $mods).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw '请指定该人物卡所在的独立角色包根目录，包内应有 mods 目录。'
    }
    $packages = @(Get-ChildItem -LiteralPath $mods -File -Recurse -Filter '*.zipmod' -Attributes !ReparsePoint)
    if (!$packages.Count) { throw '角色包没有可用于实机对照的 zipmod。' }
}
[void](New-Item -ItemType Directory -Path $Output)
'{"cases":[]}' | Set-Content -LiteralPath "$Output/empty.json" -Encoding utf8
& $Python "$PSScriptRoot/../creation/Prepare-GameSandbox.py" --game $Game --sandbox $Sandbox --report "$Output/empty.json"
if ($LASTEXITCODE -or !(Test-Path -LiteralPath "$Sandbox/creation-sandbox.json")) { throw '无法准备测试副本。' }
foreach ($item in @(
    'abdata/map', 'abdata/spr', 'abdata/sound/setting', 'abdata/sound/data/systemse',
    'DHH_Data', 'BepInEx/plugins/DHH_AI4.dll', 'BepInEx/plugins/HS2_BetterAA.dll',
    'BepInEx/config/BetterAA.cfg', 'UserData/setup.xml', 'UserData/config/system.xml',
    'UserData/custom/customscene.dat', 'BepInEx/plugins/XUnity.ResourceRedirector',
    'BepInEx/plugins/HS2API.dll', 'BepInEx/plugins/IllusionFixes/HS2_Fix_GravityAdjust.dll'
)) {
    $destination = Join-Path $Sandbox $item
    [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($destination))
    Copy-Item -LiteralPath (Join-Path $Game $item) -Destination $destination -Recurse
}
if ($CardPackage) {
    # 仅在对照副本中加载游戏已经安装的插件。下载目录中的可执行文件不进入副本。
    $components = @(
        'BonesFramework.dll', 'HS2_Heelz.dll', 'HS2_OverlayMods.dll', 'HS2ABMX.dll', 'MoreAccessories.dll',
        'PushUpAI.dll', 'HS2_AdditionalAccessoryControls.dll', 'HS2_OutfitPainter.dll',
        'HS2_Plugins/HS2_InvisibleBody.dll', 'HS2_Plugins/HS2_EyeControl.dll', 'HS2_Plugins/HS2_MaterialEditor.dll'
    )
    if ($SkinnedAccessories) {
        # 有独立骨架的饰品缺少此组件时会带偏整个人物，无法作为正常站姿的参照。
        $components = @('HS2_Hooah.dll') + $components
    }
    $plugins = foreach ($name in $components) {
        $source = Join-Path $Game "BepInEx/plugins/$name"
        if (!(Test-Path -LiteralPath $source -PathType Leaf)) { continue }
        $target = Join-Path $Sandbox "BepInEx/plugins/$name"
        [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($target))
        Copy-Item -LiteralPath $source -Destination $target
        $name
    }
    $inventory = foreach ($file in $packages) {
        $relative = [IO.Path]::GetRelativePath($CardPackage, $file.FullName)
        $target = Join-Path $Sandbox $relative
        [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($target))
        Copy-Item -LiteralPath $file.FullName -Destination $target
        $hash = (Get-FileHash -LiteralPath $target).Hash
        if ($hash -ne (Get-FileHash -LiteralPath $file.FullName).Hash) { throw "副本校验失败 $relative" }
        [ordered]@{ path = $relative; sha256 = $hash }
    }
    ConvertTo-Json -InputObject @($inventory.path) | Set-Content -LiteralPath "$Output/mods.json" -Encoding utf8
    [ordered]@{ mods = @($inventory); plugins = @($plugins) } | ConvertTo-Json -Depth 4 |
        Set-Content -LiteralPath "$Output/package.json" -Encoding utf8
}
$managed = "$Sandbox/HoneySelect2_Data/Managed"
$refs = @('mscorlib.dll','System.dll','System.Core.dll','System.Runtime.Serialization.dll','System.Xml.dll',
    'Assembly-CSharp.dll','IL.dll','Assembly-CSharp-firstpass.dll') +
    @(Get-ChildItem -LiteralPath $managed -Filter 'UnityEngine*.dll' -Name)
$refs = @($refs | ForEach-Object { "-r:$managed/$_" })
& $Compiler -nologo -noconfig -nostdlib+ -target:library "-out:$Sandbox/BepInEx/plugins/MakerReference.dll" "-r:$Sandbox/BepInEx/core/BepInEx.dll" @refs "$PSScriptRoot/MakerReference.cs"
if ($LASTEXITCODE) { throw '无法编译实机对照插件。' }

$start = [Diagnostics.ProcessStartInfo]::new($Runner)
$start.UseShellExecute = $false
$start.CreateNoWindow = $true
$start.Environment['HS2_REFERENCE_OUTPUT'] = $Output
$start.Environment['HS2_REFERENCE_CARD'] = $Card
$start.Environment['HS2_REFERENCE_HEIGHT'] = "$Height"
$start.Environment['HS2_REFERENCE_CAMERAS'] = $Cameras
$start.Environment['HS2_REFERENCE_PORTRAIT_ONLY'] = if ($PortraitOnly) { '1' } else { '0' }
if ($CardPackage) { $start.Environment['HS2_REFERENCE_IMAGES_ONLY'] = '1' }
$start.Environment['HS2_REFERENCE_CONTINUOUS'] = if ($ContinuousViews) { '1' } else { '0' }
$start.Environment['HS2_REFERENCE_REPEAT'] = if ($RepeatViews) { '1' } else { '0' }
$start.Environment['MONO_THREADS_PER_CPU'] = '1'
$player = Join-Path $Sandbox 'HoneySelect2.exe'
# 参考插件在批处理模式下手动渲染到纹理，不创建游戏窗口。
foreach ($value in @($player, $Sandbox, "$Output/player.log", '240', '-batchmode', '-silent-crashes',
    '-force-d3d11', '-screen-width', '1280', '-screen-height', '720', '-logFile', "$Output/unity.log")) {
    [void]$start.ArgumentList.Add($value)
}
# 启动时限制 Unity 工作线程数，之后为 DHH 加载恢复原处理器掩码。
$self = Get-Process -Id $PID
$mask = $self.ProcessorAffinity
$job = $null
try {
    try {
        $self.ProcessorAffinity = [IntPtr]($mask.ToInt64() -band (-$mask.ToInt64()))
        $job = [Diagnostics.Process]::Start($start)
    } finally {
        $self.ProcessorAffinity = $mask
    }
    if (!$job.WaitForExit(10000)) {
        $children = Get-CimInstance Win32_Process -Filter "ParentProcessId = $($job.Id)"
        foreach ($child in $children) {
            if ($child.ExecutablePath -ne $player -or $child.CreationDate -lt $job.StartTime) { continue }
            $p = Get-Process -Id $child.ProcessId -ErrorAction SilentlyContinue
            if ($p -and $p.Path -eq $player -and [Math]::Abs(($p.StartTime - $child.CreationDate).Ticks) -lt 10) {
                $p.ProcessorAffinity = $mask
            }
        }
        while (!$job.WaitForExit(500)) { }
    }
    if ($job.ExitCode -ne 0) { throw "参考采集进程退出码 $($job.ExitCode)，请检查 $Output 中的日志。" }
} finally {
    # 取消或异常时使用本次启动的进程句柄。关闭运行器会同时释放其持有的游戏作业。
    if ($job) {
        if (!$job.HasExited) {
            $job.Kill()
            $job.WaitForExit()
        }
        $job.Dispose()
    }
}
if ((Test-Path -LiteralPath "$Output/error.txt") -or !(Test-Path -LiteralPath "$Output/fixture.json")) {
    throw "实机采集未完成，请检查 $Output 中的日志。"
}
$fixture = Get-Content -LiteralPath "$Output/fixture.json" -Raw | ConvertFrom-Json
if ($fixture.CardHash -ne (Get-FileHash -LiteralPath $Card).Hash -or $fixture.Height -ne $Height) {
    throw '卡片或分辨率不一致。'
}
Get-Content -LiteralPath "$Output/environment.txt"
