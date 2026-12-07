# Shiguan engine smoke test (ASCII only, PS 5.1 compatible)
# Usage: powershell -File smoke.ps1 [-Root <store dir>]
# Exit codes: 0 = pass, 1 = fail, 2 = skipped (engine assets missing)
param([string]$Root = "")

$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$pkg = Split-Path -Parent $here
$exe = Join-Path $pkg 'engine\shiguan.exe'
$model = Join-Path $pkg 'models\model_quantized.onnx'
$ort = Join-Path $pkg 'engine\onnxruntime.dll'

if (-not (Test-Path $exe)) { Write-Host 'SKIP: engine binary missing'; exit 2 }
if (-not (Test-Path $model)) { Write-Host 'SKIP: model missing (run scripts/setup.ps1 first)'; exit 2 }
if (-not (Test-Path $ort)) { Write-Host 'SKIP: onnxruntime.dll missing'; exit 2 }

if (-not $Root) { $Root = Join-Path $env:TEMP ('shiguan-smoke-' + [guid]::NewGuid().ToString('N').Substring(0, 8)) }
$Root = [IO.Path]::GetFullPath($Root)
$db = Join-Path $Root 'meta\index.db'
New-Item -ItemType Directory -Force -Path (Join-Path $Root 'meta') | Out-Null

$fail = 0
function Check($name, $cond, $detail) {
    if ($cond) { Write-Host ('PASS ' + $name) }
    else { Write-Host ('FAIL ' + $name + ' :: ' + $detail); $script:fail = $script:fail + 1 }
}

$ops = @(
    '{"op":"ping"}',
    '{"op":"write","id":"smoke_m1","text":"smoke test memory about deployment rollback","domain":"dev","type":"fact"}',
    '{"op":"index"}',
    '{"op":"query","text":"deployment rollback","k":3}',
    '{"op":"shutdown"}'
)
$out = @($ops | & $exe serve $Root $db 2>&1 | ForEach-Object { [string]$_ })
$jsonLines = @($out | Where-Object { $_.Trim().StartsWith('{') })
Check 'engine replies' ($jsonLines.Count -ge 4) ('lines=' + $jsonLines.Count + ' raw=' + (($out | Select-Object -First 2) -join ' | '))

$ping = $null
$idx = $null
$qr = $null
if ($jsonLines.Count -ge 3) {
    $ping = $jsonLines[0] | ConvertFrom-Json
    $idx = $jsonLines[2] | ConvertFrom-Json
    $qr = $jsonLines[3] | ConvertFrom-Json
}
Check 'ping ok' ($ping -and $ping.ok -ne $false) ('ping=' + $jsonLines[0])
Check 'index total>=1' ($idx -and [int]$idx.total -ge 1) ('index=' + $jsonLines[2])
Check 'query matches>=1' ($qr -and @($qr.matches).Count -ge 1) ('query=' + $jsonLines[3])

# cleanup
Remove-Item $Root -Recurse -Force -ErrorAction SilentlyContinue
if ($fail -gt 0) { Write-Host ('SMOKE FAILED (' + $fail + ')'); exit 1 }
Write-Host 'SMOKE PASS'
exit 0
