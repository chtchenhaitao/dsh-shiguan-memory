# First-run asset setup: download ONNX Runtime DLLs and the bge-small-zh-v1.5 model.
# Engine exe ships with the package; large assets are fetched here.
# Primary source: nuget.org packages (no python needed). Fallback: pip (if python exists).
# NOTE: keep this file ASCII-only (Windows PowerShell 5.1 reads BOM-less scripts as ANSI/GBK).
$ErrorActionPreference = 'Continue'
$pkg = Split-Path -Parent $PSScriptRoot
$engine = Join-Path $pkg 'engine'
$models = Join-Path $pkg 'models'
$tmp = Join-Path $env:TEMP 'shiguan-setup'
New-Item -ItemType Directory -Force -Path $engine, $models, $tmp | Out-Null

$ORT_VERSION = '1.20.1'
$DML_VERSION = '1.15.2'

function Get-RemoteFile($urls, $out) {
    foreach ($u in $urls) {
        try {
            Invoke-WebRequest -Uri $u -OutFile $out -UseBasicParsing -TimeoutSec 900
            return $true
        } catch {
        }
    }
    return $false
}

function Expand-Zip($zipPath, $dest) {
    # Expand-Archive only accepts .zip: normalise the extension first
    $z = $zipPath + '.zip'
    Copy-Item $zipPath $z -Force
    Remove-Item $dest -Recurse -Force -ErrorAction SilentlyContinue
    Expand-Archive -Path $z -DestinationPath $dest -Force
}

# 1) embedding model + tokenizer (hf-mirror first, huggingface as fallback)
$modelPath = Join-Path $models 'model_quantized.onnx'
if (-not (Test-Path $modelPath)) {
    $ok = Get-RemoteFile @(
        'https://hf-mirror.com/Xenova/bge-small-zh-v1.5/resolve/main/onnx/model_quantized.onnx',
        'https://huggingface.co/Xenova/bge-small-zh-v1.5/resolve/main/onnx/model_quantized.onnx'
    ) $modelPath
    if (-not $ok) { Write-Warning 'shiguan: model download failed; place model_quantized.onnx into models/ manually' }
}
$tokPath = Join-Path $models 'tokenizer.json'
if (-not (Test-Path $tokPath)) {
    $ok2 = Get-RemoteFile @(
        'https://hf-mirror.com/Xenova/bge-small-zh-v1.5/resolve/main/tokenizer.json',
        'https://huggingface.co/Xenova/bge-small-zh-v1.5/resolve/main/tokenizer.json'
    ) $tokPath
    if (-not $ok2) { Write-Warning 'shiguan: tokenizer download failed' }
}

# 2) ONNX Runtime + DirectML from nuget.org (no python required)
if (-not (Test-Path (Join-Path $engine 'onnxruntime.dll'))) {
    $ortPkg = Join-Path $tmp 'ort.nupkg'
    $dmlPkg = Join-Path $tmp 'dml.nupkg'
    $okOrt = Get-RemoteFile @(
        ("https://www.nuget.org/api/v2/package/Microsoft.ML.OnnxRuntime.DirectML/" + $ORT_VERSION),
        ("https://globalcdn.nuget.org/packages/microsoft.ml.onnxruntime.directml." + $ORT_VERSION + ".nupkg")
    ) $ortPkg
    if ($okOrt) {
        $ex = Join-Path $tmp 'ort'
        Expand-Zip $ortPkg $ex
        $f = Get-ChildItem $ex -Recurse -Filter 'onnxruntime.dll' -ErrorAction SilentlyContinue |
             Where-Object { $_.FullName -match 'win-x64' } | Select-Object -First 1
        if (-not $f) { $f = Get-ChildItem $ex -Recurse -Filter 'onnxruntime.dll' -ErrorAction SilentlyContinue | Select-Object -First 1 }
        if ($f) { Copy-Item $f.FullName (Join-Path $engine 'onnxruntime.dll') -Force }
    }
    $okDml = Get-RemoteFile @(
        ("https://www.nuget.org/api/v2/package/Microsoft.AI.DirectML/" + $DML_VERSION),
        ("https://globalcdn.nuget.org/packages/microsoft.ai.directml." + $DML_VERSION + ".nupkg")
    ) $dmlPkg
    if ($okDml) {
        $ex2 = Join-Path $tmp 'dml'
        Expand-Zip $dmlPkg $ex2
        $d = Get-ChildItem $ex2 -Recurse -Filter 'DirectML.dll' -ErrorAction SilentlyContinue |
             Where-Object { $_.FullName -match 'x64-win' } | Select-Object -First 1
        if (-not $d) { $d = Get-ChildItem $ex2 -Recurse -Filter 'DirectML.dll' -ErrorAction SilentlyContinue | Select-Object -First 1 }
        if ($d) { Copy-Item $d.FullName (Join-Path $engine 'DirectML.dll') -Force }
    }
}

# 3) Fallback: pip (DirectML wheel) for environments without nuget access
if (-not (Test-Path (Join-Path $engine 'onnxruntime.dll'))) {
    $havePy = $false
    try { python --version *> $null; $havePy = $true } catch { }
    if ($havePy) {
        python -m pip download onnxruntime-directml==1.20.1 --only-binary=:all: --platform win_amd64 --python-version 313 --no-deps -d $tmp -i https://pypi.tuna.tsinghua.edu.cn/simple --timeout 600 *> $null
        $whl = Get-ChildItem $tmp -Filter 'onnxruntime_directml*.whl' -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($whl) {
            $ex3 = Join-Path $tmp 'wheel'
            Expand-Zip $whl.FullName $ex3
            foreach ($n in @('onnxruntime.dll', 'DirectML.dll', 'onnxruntime_providers_shared.dll')) {
                $f = Get-ChildItem $ex3 -Recurse -Filter $n -ErrorAction SilentlyContinue | Select-Object -First 1
                if ($f) { Copy-Item $f.FullName (Join-Path $engine $n) -Force }
            }
        }
    }
    if (-not (Test-Path (Join-Path $engine 'onnxruntime.dll'))) {
        Write-Warning 'shiguan: onnxruntime download failed; place onnxruntime.dll (+DirectML.dll) into engine/ manually'
    }
}

$ec = (Get-ChildItem $engine -ErrorAction SilentlyContinue | Measure-Object).Count
$mc = (Get-ChildItem $models -ErrorAction SilentlyContinue | Measure-Object).Count
Write-Output "shiguan: setup done. engine files=$ec models files=$mc"
