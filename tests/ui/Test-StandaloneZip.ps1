[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Archive,
    [Parameter(Mandatory = $true)][ValidatePattern('^[A-Fa-f0-9]{64}$')][string]$SHA256,
    [string]$FixtureTool = (Join-Path $PSScriptRoot 'hs2_ui_fixtures.exe'),
    [string[]]$AdditionalCards = @(),
    [string]$Output = (Join-Path $PWD ('StandaloneCheck-' + [Guid]::NewGuid().ToString('N')))
)
$ErrorActionPreference = 'Stop'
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
    evidenceScope = 'Module samples, process IO totals, isolated data snapshots. No system-wide path trace.'
    started = [DateTime]::UtcNow.ToString('o')
} | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $dest 'run.json') -Encoding UTF8
& (Join-Path $PSScriptRoot 'Invoke-CppWinUiSmoke.ps1') -Executable $exe[0].FullName -FixtureTool $helper -AdditionalCards $AdditionalCards -EvidenceDirectory (Join-Path $dest 'evidence') |
    Tee-Object -FilePath (Join-Path $dest 'smoke.log')
$modules = Import-Csv -LiteralPath (Join-Path $dest 'evidence/modules.csv')
if (!$modules -or @(Import-Csv -LiteralPath (Join-Path $dest 'evidence/preview-inputs.csv')).Count -ne (5 + 3 * $AdditionalCards.Count) -or
    @(Import-Csv -LiteralPath (Join-Path $dest 'evidence/io.csv')).Count -ne (10 + 2 * $AdditionalCards.Count)) {
    throw 'Incomplete preview evidence'
}
Write-Output "PASS portable application, SHA256 $SHA256, evidence $dest"
