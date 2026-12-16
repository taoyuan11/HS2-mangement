[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Executable,
    [Parameter(Mandatory = $true)][string]$FixtureTool,
    [string]$EvidenceDirectory,
    [string[]]$AdditionalCards = @()
)
$ErrorActionPreference = 'Stop'
$sourceExe = (Resolve-Path -LiteralPath $Executable).Path
$fixture = (Resolve-Path -LiteralPath $FixtureTool).Path
if ($EvidenceDirectory) {
    $EvidenceDirectory = [IO.Path]::GetFullPath($EvidenceDirectory)
    New-Item -ItemType Directory -Path $EvidenceDirectory -ErrorAction Stop | Out-Null
    # 仅采集本次启动的进程。I/O 计数包括管道等设备，不能代替全路径文件跟踪。
    if (!('HS2Smoke.Io' -as [type])) {
        Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
namespace HS2Smoke {
    [StructLayout(LayoutKind.Sequential)]
    public struct Counts {
        public ulong Reads, Writes, Other, BytesRead, BytesWritten, OtherBytes;
    }
    public static class Io {
        [DllImport("kernel32.dll", SetLastError=true)]
        static extern bool GetProcessIoCounters(IntPtr handle, out Counts counters);
        public static Counts Sample(IntPtr handle) {
            Counts c;
            if (!GetProcessIoCounters(handle, out c))
                throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
            return c;
        }
    }
}
'@
    }
}
$data = Join-Path $env:LOCALAPPDATA ('HS2Manager/Tests/cpp-winui/' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $data -Force | Out-Null
$package = Join-Path $data 'Package'
New-Item -ItemType Directory -Path $package | Out-Null
# 使用独立程序副本；最后必须能完整删除运行库，才能证明没有进程/崩溃快照占用。
Get-ChildItem -LiteralPath (Split-Path -Parent $sourceExe) -Force | Where-Object { $_.Name -notmatch '^Data(?:\.|$)' } | ForEach-Object {
    Copy-Item -LiteralPath $_.FullName -Destination $package -Recurse
}
$exe = Join-Path $package ([IO.Path]::GetFileName($sourceExe))
@{ GamePath = (Join-Path $data 'NoGame')
    Theme = 'Light'
    WindowWidth = 1100
    WindowHeight = 700
} | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $data 'settings.json') -Encoding utf8

function Stop-VerifiedSmokeWindow([Diagnostics.Process]$Owned, [int]$ProcessNumber, [datetime]$Created, [string]$Image) {
    $Owned.Refresh()
    if ($Owned.HasExited) { return }
    if ($Owned.Id -ne $ProcessNumber -or $Owned.StartTime.ToUniversalTime() -ne $Created -or
        $Owned.Path -ne [IO.Path]::GetFullPath($Image)) {
        throw '窗口身份发生变化，拒绝结束进程。'
    }
    $Owned.Kill()
}

function Wait-PreviewReady([Diagnostics.Process]$Owned, [string]$Expected) {
    Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
    $scope = [Windows.Automation.TreeScope]::Descendants
    $fileCondition = [Windows.Automation.PropertyCondition]::new(
        [Windows.Automation.AutomationElement]::NameProperty, $Expected)
    $viewCondition = [Windows.Automation.PropertyCondition]::new(
        [Windows.Automation.AutomationElement]::AutomationIdProperty, 'ActionMainWindow40')
    $deadline = [DateTime]::UtcNow.AddSeconds(60)
    do {
        if ($Owned.WaitForExit(175)) { throw "WinUI exited before preview was ready ($Expected)." }
        try {
            $root = [Windows.Automation.AutomationElement]::FromHandle($Owned.MainWindowHandle)
            $file = $root.FindFirst($scope, $fileCondition)
            $view = $root.FindFirst($scope, $viewCondition)
            if ($file -and $view -and $view.Current.IsEnabled -and !$view.Current.IsOffscreen) {
                Write-Output "PASS rendered $Expected, camera commands enabled in process $($Owned.Id)"
                return
            }
        }
        catch [Windows.Automation.ElementNotAvailableException] {
            # Preview controls are recreated when switching cards.
        }
    } while ([DateTime]::UtcNow -lt $deadline)
    throw "Preview did not become ready for $Expected (name match $([bool]$file), camera $([bool]$view))."
}

function Send-PreviewRequest([string]$DataDirectory, [string]$Path) {
    $other = Start-Process -WindowStyle Hidden -FilePath $exe -WorkingDirectory $package -PassThru -ArgumentList @(
        '--preview', ('"' + $Path + '"'), '--data', ('"' + $DataDirectory + '"'))
    try {
        $created = $other.StartTime.ToUniversalTime()
        Write-Output "Preview activation $($other.Id) $($created.ToString('o')) $exe"
        if (!$other.WaitForExit(12000) -or $other.ExitCode -ne 0) { throw 'Second preview activation failed.' }
    }
    finally {
        if (!$other.HasExited -and (!$other.CloseMainWindow() -or !$other.WaitForExit(5000))) {
            Stop-VerifiedSmokeWindow $other $other.Id $created $exe
            $other.WaitForExit()
        }
        $other.Dispose()
    }
}

function Test-WindowStartup([string]$DataDirectory, [string]$Label, [switch]$ForceExit, [int]$SettleMilliseconds = 2500,
                           [string[]]$OpenCards = @()) {
    $owned = $null
    $ownedId = 0
    try {
        # 显示真实窗口，使首次布局及封面加载参与检查。
        $arguments = @('--data', ('"' + $DataDirectory + '"'))
        if ($OpenCards) { $arguments += '"' + $OpenCards[0] + '"' }
        $owned = Start-Process -WindowStyle Hidden -FilePath $exe -WorkingDirectory $package -ArgumentList $arguments -PassThru
        $ownedId = $owned.Id
        $created = $owned.StartTime.ToUniversalTime()
        Write-Output "Smoke window $ownedId $($created.ToString('o')) $exe"
        $deadline = [DateTime]::UtcNow.AddSeconds(30)
        do {
            Start-Sleep -Milliseconds 150
            $owned.Refresh()
            if ($owned.HasExited) {
                $log = Join-Path $DataDirectory 'native-error.log'
                if (Test-Path -LiteralPath $log) {
                    Get-Content -LiteralPath $log | Write-Output
                }
                throw "C++ WinUI 启动失败：$($owned.ExitCode)"
            }
        } while ((!$owned.MainWindowHandle -or $owned.MainWindowTitle -ne 'HS2 Manager') -and [DateTime]::UtcNow -lt $deadline)
        if (!$owned.MainWindowHandle -or $owned.MainWindowTitle -ne 'HS2 Manager') {
            throw '未发现 WinUI 主窗口。'
        }
        if (!(Test-Path -LiteralPath (Join-Path $DataDirectory 'library.db'))) {
            throw '未创建独立测试资料库。'
        }
        $managed = @($owned.Modules | Where-Object { $_.ModuleName -match '^(coreclr|clr|hostfxr|hostpolicy|mscoree|Unity|mono-2\.0)' })
        if ($managed.Count) {
            throw ('加载了非原生运行时：' + ($managed.ModuleName -join ', '))
        }
        # 覆盖异步封面加载、首次扫描及结果刷新，不能只检查窗口刚创建的瞬间。
        if ($owned.WaitForExit($SettleMilliseconds)) {
            throw "WinUI 异步启动失败（$Label）：$($owned.ExitCode)"
        }
        for ($cardIndex = 0; $cardIndex -lt $OpenCards.Length; ++$cardIndex) {
            if ($cardIndex) { Send-PreviewRequest $DataDirectory $OpenCards[$cardIndex] }
            Wait-PreviewReady $owned ([IO.Path]::GetFileName($OpenCards[$cardIndex]))
            if ($EvidenceDirectory) {
                [pscustomobject]@{Stage=$Label; Process=$ownedId; File=$OpenCards[$cardIndex]
                    SHA256=(Get-FileHash -LiteralPath $OpenCards[$cardIndex]).Hash} |
                    Export-Csv -LiteralPath (Join-Path $EvidenceDirectory 'preview-inputs.csv') -Append -Encoding UTF8
            }
        }
        if ($EvidenceDirectory) {
            $owned.Refresh()
            $modules = @($owned.Modules)
            $io = [HS2Smoke.Io]::Sample($owned.Handle)
            [pscustomobject]@{Stage=$Label; Process=$ownedId; Started=$created.ToString('o')
                Reads=$io.Reads; Writes=$io.Writes; BytesRead=$io.BytesRead; BytesWritten=$io.BytesWritten} |
                Export-Csv -LiteralPath (Join-Path $EvidenceDirectory 'io.csv') -Append -Encoding UTF8
            Get-ChildItem -LiteralPath $DataDirectory -Recurse -File -Force |
                Where-Object { !$_.FullName.StartsWith($package + '\', [StringComparison]::OrdinalIgnoreCase) } |
                ForEach-Object {
                    [pscustomobject]@{Stage=$Label; Process=$ownedId; File=$_.FullName.Substring($data.Length + 1)
                        Length=$_.Length; Modified=$_.LastWriteTimeUtc.ToString('o')}
                } | Export-Csv -LiteralPath (Join-Path $EvidenceDirectory 'data-snapshots.csv') -Append -Encoding UTF8
            $modules | ForEach-Object {
                [pscustomobject]@{Stage=$Label; Process=$ownedId; Started=$created.ToString('o'); File=$_.FileName}
            } | Export-Csv -LiteralPath (Join-Path $EvidenceDirectory 'modules.csv') -Append -Encoding UTF8
            if ($modules | Where-Object { $_.FileName -match '[\\/](BepInEx|abdata|HoneySelect2_Data)[\\/]' -or
                $_.ModuleName -match '^(UnityPlayer|GameAssembly|Assembly-CSharp|BepInEx|mono-2\.0).*\.dll$' }) {
                throw '检测到游戏或插件运行库。'
            }
        }
        if ($ForceExit) {
            Stop-VerifiedSmokeWindow $owned $ownedId $created $exe
        }
        elseif (!$owned.CloseMainWindow()) {
            throw '无法请求主窗口关闭。'
        }
        if (!$owned.WaitForExit(30000)) {
            throw 'WinUI 关闭时未完成任务清理。'
        }
        if (!$ForceExit -and $owned.ExitCode -ne 0) {
            throw "WinUI 关闭异常：$($owned.ExitCode)"
        }
        $log = Join-Path $DataDirectory 'native-error.log'
        if ((Test-Path -LiteralPath $log) -and (Get-Item -LiteralPath $log).Length -gt 0) {
            throw ("WinUI 启动或退出出现异常（$Label）：" + (Get-Content -LiteralPath $log -Raw))
        }
        Write-Output "PASS C++ WinUI $Label, isolated SQLite, no CLR modules, process exit $($owned.ExitCode)"
    }
    finally {
        if ($owned) {
            $owned.Refresh()
            if (!$owned.HasExited) {
                if (!$owned.CloseMainWindow() -or !$owned.WaitForExit(5000)) {
                    Stop-VerifiedSmokeWindow $owned $ownedId $created $exe
                    $owned.WaitForExit()
                }
            }
            $owned.Dispose()
        }
    }
    $remaining = @(Get-CimInstance Win32_Process -Filter "ProcessId=$ownedId OR ParentProcessId=$ownedId")
    if ($remaining.Count) {
        throw ("WinUI 退出后残留进程或崩溃快照：" + ($remaining.ProcessId -join ', '))
    }
}

try {
    Test-WindowStartup $data 'empty library'
    $source = Join-Path $data '角色 包'
    New-Item -ItemType Directory -Path $source | Out-Null
    $first = Join-Path $source '预览 女.PnG'
    $second = Join-Path $source '预览 男.png'
    Copy-Item -LiteralPath (Join-Path $package 'Resources/Standalone/female.png') -Destination $first
    Copy-Item -LiteralPath (Join-Path $package 'Resources/Standalone/male.png') -Destination $second
    $inputs = @($first, $second)
    $before = (Get-FileHash -LiteralPath $inputs).Hash
    Test-WindowStartup $data 'open card and forward to existing preview' -OpenCards $inputs -SettleMilliseconds 0
    if (Compare-Object $before (Get-FileHash -LiteralPath $inputs).Hash) { throw 'Preview changed a source PNG.' }
    if (@(Get-ChildItem -LiteralPath (Join-Path $data 'TemporaryPreview') -Force).Count) {
        throw 'Temporary preview outlived its window.'
    }
    Test-WindowStartup $data 'forced termination' -ForceExit
    Test-WindowStartup $data 'restart after forced termination'
    if ($EvidenceDirectory) {
        $edit = Join-Path $data 'StandaloneEdit'
        & $fixture --edit-copy $edit $first
        if ($LASTEXITCODE) { throw 'Import and edit failed.' }
        $log = Join-Path $edit 'roundtrip.json'
        $files = Get-Content -LiteralPath $log -Raw -Encoding UTF8 | ConvertFrom-Json
        Copy-Item -LiteralPath $log -Destination $EvidenceDirectory
        Test-WindowStartup (Join-Path $edit 'Data') 'edited library' -OpenCards @($files.imported,$files.edited) -SettleMilliseconds 0
        Test-WindowStartup (Join-Path $edit 'Data') 'reopen edited preview' -OpenCards @($files.edited) -SettleMilliseconds 0
        & $fixture --reopen-copy $edit
        if ($LASTEXITCODE) { throw 'Edited library did not survive restart.' }
        if (Compare-Object $before (Get-FileHash -LiteralPath $inputs).Hash) { throw 'Source image changed.' }
        $number = 0
        foreach ($card in $AdditionalCards) {
            $number++
            $sourcePath = (Resolve-Path -LiteralPath $card).Path
            $originalHash = (Get-FileHash -LiteralPath $sourcePath).Hash
            $copy = Join-Path $data "Independent-$number.png"
            Copy-Item -LiteralPath $sourcePath -Destination $copy
            $case = Join-Path $data "Additional-$number"
            & $fixture --edit-copy $case $copy
            if ($LASTEXITCODE) { throw "Additional input $number failed to import or edit" }
            $saved = Get-Content -LiteralPath (Join-Path $case 'roundtrip.json') -Raw -Encoding UTF8 | ConvertFrom-Json
            Test-WindowStartup (Join-Path $case 'Data') "sample $number" -OpenCards @($saved.imported,$saved.edited) -SettleMilliseconds 0
            Test-WindowStartup (Join-Path $case 'Data') "sample $number restart" -OpenCards @($saved.edited) -SettleMilliseconds 0
            & $fixture --reopen-copy $case
            if ($LASTEXITCODE -or $originalHash -ne $saved.original -or
                (Get-FileHash -LiteralPath $sourcePath).Hash -ne $originalHash) { throw "Sample $number changed" }
            Copy-Item -LiteralPath (Join-Path $case 'roundtrip.json') -Destination (Join-Path $EvidenceDirectory "sample-$number.json")
        }
    }
    $fixtureRoot = Join-Path $data 'Fixture'
    & $fixture $fixtureRoot (Join-Path (Split-Path -Parent $exe) 'Assets/Brand/hs2-manager.png')
    if ($LASTEXITCODE -ne 0) {
        throw '无法生成独立 WinUI 人物库。'
    }
    $populatedData = Join-Path $fixtureRoot 'Data'
    # 首次索引从空数据库开始，再验证已有资料库和第二次启动。
    $scanData = Join-Path $data 'FirstScan'
    New-Item -ItemType Directory -Path $scanData | Out-Null
    Copy-Item -LiteralPath (Join-Path $populatedData 'settings.json') -Destination $scanData
    Test-WindowStartup $scanData 'close during first scan' -SettleMilliseconds 0
    Test-WindowStartup $scanData 'first card scan'
    & $fixture --verify $scanData
    if ($LASTEXITCODE -ne 0) {
        throw 'WinUI 首次扫描结果不完整。'
    }
    foreach ($attempt in 1..2) {
        Test-WindowStartup $populatedData "populated library restart $attempt"
        & $fixture --verify $populatedData
        if ($LASTEXITCODE -ne 0) {
            throw 'WinUI 重启后人物库不完整。'
        }
    }
}
finally {
    $resolvedPackage = [IO.Path]::GetFullPath($package)
    if ([IO.Path]::GetDirectoryName($resolvedPackage) -ne [IO.Path]::GetFullPath($data) -or
        [IO.Path]::GetFileName($resolvedPackage) -ne 'Package') {
        throw 'WinUI 测试程序清理路径越界。'
    }
    if (Test-Path -LiteralPath $resolvedPackage) {
        Remove-Item -LiteralPath $resolvedPackage -Recurse -Force
    }
}
Write-Output 'PASS deleted the complete executable/runtime directory after all WinUI exit checks'
if ($EvidenceDirectory) {
    $testRoot = [IO.Path]::GetFullPath((Join-Path $env:LOCALAPPDATA 'HS2Manager/Tests/cpp-winui'))
    $ownedRoot = (Get-Item -LiteralPath $data).FullName
    if ([IO.Path]::GetDirectoryName($ownedRoot) -ne $testRoot -or
        [IO.Path]::GetFileName($ownedRoot) -notmatch '^[a-f0-9]{32}$' -or
        (Get-Item -LiteralPath $ownedRoot).Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw 'Invalid smoke test directory'
    }
    Remove-Item -LiteralPath $ownedRoot -Recurse -Force
}
