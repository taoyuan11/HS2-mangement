[CmdletBinding()]
param([Parameter(Mandatory = $true)][string]$Package, [Parameter(Mandatory = $true)][string]$Checker)
$ErrorActionPreference = 'Stop'
$source = [IO.Path]::GetFullPath((Resolve-Path -LiteralPath $Package).Path)
$testParent = [IO.Path]::GetFullPath((Join-Path $env:LOCALAPPDATA 'HS2Manager/Tests'))
$root = Join-Path $testParent ('update-process-' + [Guid]::NewGuid().ToString('N'))
$installation = Join-Path $root 'Old installation'
$data = Join-Path $installation 'Data'
$Checker = (Resolve-Path -LiteralPath $Checker).Path
if ([IO.Path]::GetFileName($Checker) -ne 'hs2_update_checks.exe') {
    throw '只允许使用无界面的 hs2_update_checks.exe。'
}
$cache = ''
try {
    New-Item -ItemType Directory -Path $installation -Force | Out-Null
    & robocopy.exe $source $installation /E /MT:4 /R:1 /W:1 /NFL /NDL /NJH /NJS /NP | Out-Null
    if ($LASTEXITCODE -ge 8) {
        throw '无法准备隔离安装副本。'
    }
    $info = Join-Path $installation 'package-info.json'
    $metadata = Get-Content -LiteralPath $info -Raw -Encoding UTF8 | ConvertFrom-Json
    $metadata.version = '1.4.9'
    $metadata | ConvertTo-Json | Set-Content -LiteralPath $info -Encoding utf8
    $manifestPath = Join-Path $installation 'package-files.json'
    # Windows PowerShell 5.1 将整个 JSON 数组作为一个管道对象输出，先接收结果再转为数组。
    $manifest = Get-Content -LiteralPath $manifestPath -Raw -Encoding UTF8 | ConvertFrom-Json
    $manifest = @($manifest)
    foreach ($entry in $manifest) {
        if ($entry.Path -eq 'package-info.json') {
            $entry.Bytes = (Get-Item -LiteralPath $info).Length
            $entry.SHA256 = (Get-FileHash -LiteralPath $info).Hash
        }
    }
    $oldOnly = Join-Path $installation 'obsolete-test.txt'
    'obsolete' | Set-Content -LiteralPath $oldOnly -Encoding utf8
    $manifest += @{ Path = 'obsolete-test.txt'
        Bytes = (Get-Item -LiteralPath $oldOnly).Length
        SHA256 = (Get-FileHash -LiteralPath $oldOnly).Hash
    }
    $manifest | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $manifestPath -Encoding utf8
    New-Item -ItemType Directory -Path $data -Force | Out-Null
    @{ GamePath = (Join-Path $root 'NoGame')
        AutoCheckUpdates = $false
        Theme = 'Light'
    } | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $data 'settings.json') -Encoding utf8
    'keep user file' | Set-Content -LiteralPath (Join-Path $installation 'agent.json') -Encoding utf8
    'test database' | Set-Content -LiteralPath (Join-Path $data 'library.db') -Encoding UTF8
    $preserved = @('agent.json', 'Data/settings.json', 'Data/library.db') | ForEach-Object { Join-Path $installation $_ }
    $before = Get-FileHash -LiteralPath $preserved
    $result = @(& $Checker --install-test-copy $installation $source $data)
    $exitCode = $LASTEXITCODE
    foreach ($line in $result) {
        if ($line -cmatch '^CACHE:([0-9a-fA-F]{24})$') {
            $cache = Join-Path $env:LOCALAPPDATA "HS2Manager/Updates/$($Matches[1])"
        }
    }
    if ($exitCode -ne 0 -or !$cache) {
        throw "无界面更新事务失败（$exitCode）。"
    }
    if ((Compare-Object $before (Get-FileHash -LiteralPath $preserved) -Property Path, Hash) -or
        (Test-Path -LiteralPath $oldOnly) -or (Test-Path -LiteralPath (Join-Path $installation '.hs2-update-pending'))) {
        throw '数据保留或旧文件清理不符。'
    }
    $newInfo = Get-Content -LiteralPath $info -Raw -Encoding UTF8 | ConvertFrom-Json
    $expected = Get-Content -LiteralPath (Join-Path $source 'package-info.json') -Raw -Encoding UTF8 | ConvertFrom-Json
    if ($newInfo.version -ne $expected.version) {
        throw '安装后版本不符。'
    }
    Write-Output 'PASS headless update request, replacement, transaction completion and data preservation.'
}
finally {
    # 仅清理本次创建且已确认位于测试父目录内的副本。
    if ([IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($root)) -ne $testParent -or
        ![IO.Path]::GetFileName($root).StartsWith('update-process-')) {
        throw '测试清理路径越界。'
    }
    if (Test-Path -LiteralPath $root) {
        Remove-Item -LiteralPath $root -Recurse -Force
    }
    if ($cache) {
        $allowed = [IO.Path]::GetFullPath((Join-Path $env:LOCALAPPDATA 'HS2Manager/Updates'))
        $resolved = [IO.Path]::GetFullPath($cache)
        if ([IO.Path]::GetDirectoryName($resolved) -ne $allowed -or [IO.Path]::GetFileName($resolved) -notmatch '^[0-9a-f]{24}$') {
            throw '更新测试缓存路径越界。'
        }
        if (Test-Path -LiteralPath $resolved) {
            Remove-Item -LiteralPath $resolved -Recurse -Force
        }
    }
}
