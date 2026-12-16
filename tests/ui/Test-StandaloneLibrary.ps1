[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$FixtureTool,
    [Parameter(Mandatory = $true)][string]$Builtin,
    [Parameter(Mandatory = $true)][string]$Cover,
    [string[]]$AdditionalCards = @(),
    [string]$EvidenceDirectory
)
$ErrorActionPreference = 'Stop'
$tool = (Resolve-Path -LiteralPath $FixtureTool).Path
if ([IO.Path]::GetFileName($tool) -ne 'hs2_ui_fixtures.exe') {
    throw '只允许使用无界面的 hs2_ui_fixtures.exe。'
}

function Invoke-LibraryCheck {
    & $tool @args
    if ($LASTEXITCODE -ne 0) {
        throw "资料库检查失败（$LASTEXITCODE）：$($args[0])"
    }
}

if ($EvidenceDirectory) {
    New-Item -ItemType Directory -Path $EvidenceDirectory | Out-Null
}
$parent = [IO.Path]::GetFullPath((Join-Path $env:LOCALAPPDATA 'HS2Manager/Tests'))
$name = 'headless-' + [Guid]::NewGuid().ToString('N')
$root = Join-Path $parent $name
New-Item -ItemType Directory -Path $root | Out-Null
try {
    $fixture = Join-Path $root 'Fixture'
    $firstScan = Join-Path $root 'FirstScan'
    Invoke-LibraryCheck $fixture $Cover
    Invoke-LibraryCheck --scan $firstScan (Join-Path $fixture 'Library')
    Invoke-LibraryCheck --verify $firstScan
    Invoke-LibraryCheck --verify (Join-Path $fixture 'Data')
    Invoke-LibraryCheck --import-picture $fixture $Cover

    # 每次调用均为新的控制台进程。只把 PNG 副本交给导入服务，不带入原目录里的配套资源。
    $cards = @((Join-Path $Builtin 'female.png'), (Join-Path $Builtin 'male.png')) + $AdditionalCards
    for ($i = 0; $i -lt $cards.Count; ++$i) {
        $source = (Resolve-Path -LiteralPath $cards[$i]).Path
        $original = (Get-FileHash -LiteralPath $source).Hash
        $copy = Join-Path $root "样本 $i.PnG"
        $case = Join-Path $root "Library-$i"
        Copy-Item -LiteralPath $source -Destination $copy
        Invoke-LibraryCheck --edit-copy $case $copy
        Invoke-LibraryCheck --reopen-copy $case
        $log = Join-Path $case 'roundtrip.json'
        $record = Get-Content -LiteralPath $log -Encoding UTF8 -Raw | ConvertFrom-Json
        if ($record.original -ne $original -or (Get-FileHash -LiteralPath $source).Hash -ne $original) {
            throw "人物卡原件或副本已变化：$source"
        }
        if ($EvidenceDirectory) {
            $report = if ($i -eq 0) { 'roundtrip.json' } elseif ($i -eq 1) { 'male.json' } else { "sample-$($i - 1).json" }
            Copy-Item -LiteralPath $log -Destination (Join-Path $EvidenceDirectory $report)
        }
    }
    Write-Output "PASS headless library scan, image import and $($cards.Count) card roundtrips"
}
finally {
    $owned = Get-Item -LiteralPath $root -Force
    if ($owned.Parent.FullName -ne $parent -or $owned.Name -ne $name -or
        ($owned.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw '测试资料库清理路径越界。'
    }
    Remove-Item -LiteralPath $owned.FullName -Recurse -Force
}
