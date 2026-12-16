[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Archive,
    [Parameter(Mandatory = $true)][ValidatePattern('^[A-Fa-f0-9]{64}$')][string]$SHA256,
    [string]$FixtureTool,
    [string[]]$AdditionalCards = @(),
    [string]$Output = (Join-Path $PWD ('StandaloneCheck-' + [Guid]::NewGuid().ToString('N')))
)
$ErrorActionPreference = 'Stop'
if (!$FixtureTool) {
    $FixtureTool = Join-Path $PSScriptRoot 'hs2_ui_fixtures.exe'
}
$zip = (Resolve-Path -LiteralPath $Archive).Path
$helper = (Resolve-Path -LiteralPath $FixtureTool).Path
if ((Get-FileHash -Algorithm SHA256 -LiteralPath $zip).Hash -ne $SHA256) { throw 'Release hash mismatch' }
$dest = [IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $dest) { throw 'Choose a new output directory' }
New-Item -Path $dest -ItemType Directory | Out-Null
Add-Type -AssemblyName System.IO.Compression.FileSystem
$unpack = Join-Path $dest 'unzipped'
[IO.Compression.ZipFile]::ExtractToDirectory($zip,$unpack)
$exe = @(Get-ChildItem -LiteralPath $unpack -Recurse -File -Filter 'HS2Manager.exe')
if ($exe.Count -ne 1) { throw 'Expected one entry point' }
$runtime = $exe[0].DirectoryName
$builtin = Join-Path $runtime 'Resources/Standalone'
$manifest = Get-Content -LiteralPath (Join-Path $builtin 'manifest.json') -Raw -Encoding UTF8 | ConvertFrom-Json
foreach ($name in 'character.hsm', 'male.png', 'female.png', 'classdata.tpk') {
    $folder = if ($name -eq 'classdata.tpk') { $runtime } else { $builtin }
    if ($manifest.version -ne 1 -or (Get-FileHash -LiteralPath (Join-Path $folder $name)).Hash -ne $manifest.files.$name) {
        throw "Invalid standalone resource: $name"
    }
}
$files = @(Get-ChildItem -LiteralPath $runtime -Recurse -File)
if ($files | Where-Object {
    $_.FullName.Substring($runtime.Length) -match '[\\/](abdata|BepInEx|HoneySelect2_Data)[\\/]|\.(zipmod|unity3d)$'
}) { throw 'Unexpected game assets in portable package' }
$files | Get-FileHash -Algorithm SHA256 | Export-Csv -LiteralPath (Join-Path $dest 'package-files.csv') -Encoding UTF8
@{
    release = $SHA256
    windows = [Environment]::OSVersion.VersionString
    powershell = $PSVersionTable.PSVersion.ToString()
    fixtureTool = (Get-FileHash -LiteralPath $helper).Hash
    additionalSamples = $AdditionalCards.Count
    evidenceScope = 'Headless package hashes, library scans, imports and saved card checks. No application launch.'
    started = [DateTime]::UtcNow.ToString('o')
} | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $dest 'run.json') -Encoding UTF8
$checks = @{
    Builtin = $builtin
    Cover = Join-Path $runtime 'Assets/Brand/hs2-manager.png'
    FixtureTool = $helper
    AdditionalCards = $AdditionalCards
    EvidenceDirectory = Join-Path $dest 'evidence'
}
& (Join-Path $PSScriptRoot 'Test-StandaloneLibrary.ps1') @checks | Tee-Object -FilePath (Join-Path $dest 'library.log')
Write-Output "PASS headless portable package check, SHA256 $SHA256, evidence $dest"
