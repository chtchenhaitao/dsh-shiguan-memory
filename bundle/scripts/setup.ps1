# 首次安装资源准备：下载 ONNX Runtime DLL 与 bge-small-zh-v1.5 模型
# （引擎 exe 随包分发；大文件安装时下载，多镜像回退）
$ErrorActionPreference = 'Continue'
$pkg = Split-Path -Parent $PSScriptRoot
$engine = Join-Path $pkg 'engine'
$models = Join-Path $pkg 'models'
$tmp = Join-Path $env:TEMP 'shiguan-setup'
New-Item -ItemType Directory -Force -Path $engine, $models, $tmp | Out-Null

function Get-File($urls, $out) {
    foreach ($u in $urls) {
        try { Invoke-WebRequest -Uri $u -OutFile $out -UseBasicParsing -TimeoutSec 600; return $true } catch {}
    }
    return $false
}

# 1) 模型 + 分词器（hf-mirror 优先，官方兜底）
if (-not (Test-Path (Join-Path $models 'model_quantized.onnx'))) {
    $ok = Get-File @(
        'https://hf-mirror.com/Xenova/bge-small-zh-v1.5/resolve/main/onnx/model_quantized.onnx',
        'https://huggingface.co/Xenova/bge-small-zh-v1.5/resolve/main/onnx/model_quantized.onnx'
    ) (Join-Path $models 'model_quantized.onnx')
    if (-not $ok) { Write-Warning 'shiguan: model download failed, place model_quantized.onnx into the models/ dir manually' }
}
if (-not (Test-Path (Join-Path $models 'tokenizer.json'))) {
    $ok = Get-File @(
        'https://hf-mirror.com/Xenova/bge-small-zh-v1.5/resolve/main/tokenizer.json',
        'https://huggingface.co/Xenova/bge-small-zh-v1.5/resolve/main/tokenizer.json'
    ) (Join-Path $models 'tokenizer.json')
    if (-not $ok) { Write-Warning 'shiguan: tokenizer download failed' }
}

# 2) ONNX Runtime（DML 版优先；需要 Python/pip；失败则提示手动放置）
if (-not (Test-Path (Join-Path $engine 'onnxruntime.dll'))) {
    $havePy = $false
    try { python --version *> $null; $havePy = $true } catch {}
    if ($havePy) {
        python -m pip download onnxruntime-directml==1.20.1 --only-binary=:all: --platform win_amd64 --python-version 313 --no-deps -d $tmp -i https://pypi.tuna.tsinghua.edu.cn/simple --timeout 300 *> $null
        if (-not (Test-Path (Join-Path $tmp '*.whl'))) {
            python -m pip download onnxruntime-directml==1.20.1 --only-binary=:all: --platform win_amd64 --python-version 312 --no-deps -d $tmp --timeout 300 *> $null
        }
        $whl = Get-ChildItem $tmp -Filter 'onnxruntime_directml*.whl' | Select-Object -First 1
        if ($whl) {
            $ex = Join-Path $tmp 'dml'
            Expand-Archive -Path $whl.FullName -DestinationPath $ex -Force
            foreach ($n in @('onnxruntime.dll', 'DirectML.dll', 'onnxruntime_providers_shared.dll')) {
                $f = Get-ChildItem $ex -Recurse -Filter $n | Select-Object -First 1
                if ($f) { Copy-Item $f.FullName (Join-Path $engine $n) -Force }
            }
        }
    }
    if (-not (Test-Path (Join-Path $engine 'onnxruntime.dll'))) {
        Write-Warning 'shiguan: onnxruntime download failed (no pip or network). Manually place onnxruntime.dll (+DirectML.dll optional) into the engine/ dir. See README.'
    }
}

Write-Output 'shiguan: setup done. engine/' + ((Get-ChildItem $engine -ErrorAction SilentlyContinue).Count) + ' files, models/' + ((Get-ChildItem $models -ErrorAction SilentlyContinue).Count) + ' files'
