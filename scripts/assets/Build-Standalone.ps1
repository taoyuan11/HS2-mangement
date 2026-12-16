[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Compiler,
    [string]$Cache,
    [string]$Output
)
$ErrorActionPreference = 'Stop'
$Compiler = (Resolve-Path -LiteralPath $Compiler).Path
if ([IO.Path]::GetFileName($Compiler) -ne 'hs2_standalone_assets.exe') {
    throw '请指定原生资源编译器 hs2_standalone_assets.exe。'
}
if (!$Cache) {
    $Cache = Join-Path $PSScriptRoot '../../artifacts/standalone'
}
$Cache = [IO.Path]::GetFullPath($Cache)
if (!$Output) {
    $Output = Join-Path $Cache ('rebuilt-' + [Guid]::NewGuid().ToString('N'))
}
$Output = [IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $Output) {
    throw '请选择尚不存在的重建目录，避免覆盖已有资源。'
}
$recipe = Get-Content -Raw -Encoding UTF8 -LiteralPath (Join-Path $PSScriptRoot 'StandaloneRecipe.json') | ConvertFrom-Json
New-Item -ItemType Directory -Force -Path $Cache | Out-Null
foreach ($name in 'makehuman.zip', 'system.zip') {
    $file = Join-Path $Cache $name
    if (Test-Path -LiteralPath $file -PathType Leaf) {
        continue
    }
    $download = Join-Path $Cache ([Guid]::NewGuid().ToString('N') + '.tmp')
    try {
        $archive = $recipe.archives.$name
        Invoke-WebRequest -UseBasicParsing -Uri $archive.url -OutFile $download
        if ((Get-FileHash -LiteralPath $download -Algorithm SHA256).Hash -ne $archive.sha256) {
            throw "下载的源归档校验失败：$name"
        }
        [IO.File]::Move($download, $file)
    }
    finally {
        if (Test-Path -LiteralPath $download) {
            Remove-Item -LiteralPath $download -Force
        }
    }
}

# 缓存校验、几何构建、贴图和人物卡全部由原生编译器完成。外层只封装 HSM2 并写校验清单。
New-Item -ItemType Directory -Path (Split-Path -Parent $Output) -Force | Out-Null
& $Compiler $Cache $PSScriptRoot $Output
if ($LASTEXITCODE -ne 0) {
    throw "原生资源编译失败（$LASTEXITCODE）。"
}
$raw = Join-Path $Output 'character.msgpack'
$inputStream = [IO.File]::OpenRead($raw)
try {
    $target = [IO.File]::Open((Join-Path $Output 'character.hsm'), [IO.FileMode]::CreateNew)
    try {
        $target.Write([Text.Encoding]::ASCII.GetBytes('HSM2'), 0, 4)
        $target.Write([BitConverter]::GetBytes([uint32]$inputStream.Length), 0, 4)
        $compressed = [IO.Compression.DeflateStream]::new($target, [IO.Compression.CompressionLevel]::Optimal)
        try {
            $inputStream.CopyTo($compressed)
        }
        finally {
            $compressed.Dispose()
        }
    }
    finally {
        $target.Dispose()
    }
}
finally {
    $inputStream.Dispose()
}
Remove-Item -LiteralPath $raw
$files = [ordered]@{}
foreach ($name in 'male.png', 'female.png', 'character.hsm') {
    $files[$name] = (Get-FileHash -LiteralPath (Join-Path $Output $name) -Algorithm SHA256).Hash
}
$resources = Join-Path $PSScriptRoot '../../src/HS2Manager.NativeScene/Resources'
$files['classdata.tpk'] = (Get-FileHash -LiteralPath (Join-Path $resources 'classdata.tpk') -Algorithm SHA256).Hash
$manifest = [ordered]@{
    version = 1
    files = $files
} | ConvertTo-Json
[IO.File]::WriteAllText((Join-Path $Output 'manifest.json'), $manifest.Replace("`r`n", "`n") + "`n", [Text.UTF8Encoding]::new($false))
Write-Output "已生成独立资源：$Output"
