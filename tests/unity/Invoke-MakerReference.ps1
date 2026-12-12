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
    [string]$Python = 'python'
)
$ErrorActionPreference = 'Stop'
$Game = (Resolve-Path -LiteralPath $Game).ProviderPath
$Card = (Resolve-Path -LiteralPath $Card).ProviderPath
$Runner = (Resolve-Path -LiteralPath $Runner).ProviderPath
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
if ($Cameras) { $Cameras = (Resolve-Path -LiteralPath $Cameras).ProviderPath }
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
$start.Environment['MONO_THREADS_PER_CPU'] = '1'
$player = Join-Path $Sandbox 'HoneySelect2.exe'
foreach ($value in @($player, $Sandbox, "$Output/player.log", '240', '-screen-fullscreen', '0',
    '-force-d3d11', '-screen-width', '1280', '-screen-height', '720', '-logFile', "$Output/unity.log")) {
    [void]$start.ArgumentList.Add($value)
}
# Limit Unity worker creation during startup, then restore the inherited affinity for DHH loading.
$self = Get-Process -Id $PID
$mask = $self.ProcessorAffinity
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
    $job.WaitForExit()
}
if ((Test-Path -LiteralPath "$Output/error.txt") -or !(Test-Path -LiteralPath "$Output/fixture.json")) {
    throw "实机采集未完成，请检查 $Output 中的日志。"
}
$fixture = Get-Content -LiteralPath "$Output/fixture.json" -Raw | ConvertFrom-Json
if ($fixture.CardHash -ne (Get-FileHash -LiteralPath $Card).Hash -or $fixture.Height -ne $Height) {
    throw '卡片或分辨率不一致。'
}
Get-Content -LiteralPath "$Output/environment.txt"
