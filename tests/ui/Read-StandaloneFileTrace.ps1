[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$EvidenceDirectory,
    [Parameter(Mandatory = $true)][string]$TraceCsv,
    [string[]]$ExtraRoots = @()
)
# 分析同一轮测试单独保存的 Process Monitor CSV，保持原始跟踪和原始报告不变。
$ErrorActionPreference = 'Stop'
$evidence = (Resolve-Path -LiteralPath $EvidenceDirectory).Path
$source = (Resolve-Path -LiteralPath $TraceCsv).Path
$byProcess = @{}
foreach ($sample in (Import-Csv -LiteralPath (Join-Path $evidence 'io.csv'))) {
    $key = $sample.Process
    if ($byProcess.ContainsKey($key)) { throw "PID $key was reused. Split the trace by process lifetime." }
    $byProcess[$key] = $sample
}
if (!$byProcess.Count) { throw 'No recorded smoke window PIDs.' }
$folder = Join-Path $evidence ('trace-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $folder | Out-Null
$seen = @{}
$roots = @($ExtraRoots | ForEach-Object { [IO.Path]::GetFullPath($_).TrimEnd('\') + '\' })
$csv = Join-Path $folder 'files.csv'
Import-Csv -LiteralPath $source | ForEach-Object {
    $row = $_
    if (!$row.PID -or !$row.'Process Name' -or !$row.Operation) {
        throw 'Use a CSV export with PID, Process Name, Operation, Path, Result and Time of Day columns.'
    }
    if ($row.'Process Name' -ieq 'HS2Manager.exe' -and $byProcess.ContainsKey($row.PID) -and
        $row.Operation -match '^(CreateFile|ReadFile|WriteFile|Load Image|QueryOpen|CreateFileMapping|QueryDirectory)$') {
        if (!$row.Path -or !$row.Result -or !$row.'Time of Day') { throw 'Incomplete trace row.' }
        $suspect = $row.Path -match '[\\/](abdata|BepInEx|HoneySelect2_Data|HoneySelect2|UnityPlayer\.dll|GameAssembly\.dll|Assembly-CSharp\.dll)([\\/]|$)'
        foreach ($prefix in $roots) {
            if ($row.Path.StartsWith($prefix,[StringComparison]::OrdinalIgnoreCase)) { $suspect = $true }
        }
        $seen[$row.PID] = $true
        [pscustomobject]@{Stage=$byProcess[$row.PID].Stage; PID=$row.PID; Started=$byProcess[$row.PID].Started
            Time=$row.'Time of Day'; Operation=$row.Operation; File=$row.Path; Result=$row.Result; Review=$suspect}
    }
} | Export-Csv -LiteralPath $csv -Encoding UTF8 -NoTypeInformation
$missing = @($byProcess.Keys | Where-Object { !$seen.ContainsKey($_) })
if ($missing.Count) { throw "No file activity in supplied trace for PID(s) $($missing -join ', '). Results in $folder" }
$review = @(Import-Csv -LiteralPath $csv | Where-Object { $_.Review -eq 'True' })
@{TraceSHA256=(Get-FileHash -LiteralPath $source).Hash; PIDs=$seen.Count; Review=$review.Count
    Scope='Only the recorded WinUI main windows in this run. Check capture start/end and event loss separately.'} |
    ConvertTo-Json | Set-Content -LiteralPath (Join-Path $folder 'summary.json') -Encoding UTF8
if ($review.Count) { throw "Inspect $($review.Count) matching paths in $csv, including failed opens." }
Write-Output "Matched $($seen.Count) smoke windows. Review file activity at $csv."
