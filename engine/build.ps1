$ErrorActionPreference = 'Stop'
$root = 'D:\deepseek\shiguan'
New-Item -ItemType Directory -Force -Path "$root\build" | Out-Null

# 1) Extract onnxruntime wheel (capi header + dll)
$wheel = Get-ChildItem "$root\third_party\pipwheel\onnxruntime-*.whl" | Select-Object -First 1
if (-not $wheel) { throw "onnxruntime wheel not found, run pip download first" }
$zip = "$root\third_party\pipwheel\onnxruntime.zip"
Copy-Item $wheel.FullName $zip -Force
$ortdir = "$root\third_party\ort_wheel"
Expand-Archive -Path $zip -DestinationPath $ortdir -Force
$capi = Get-ChildItem "$ortdir" -Recurse -Filter onnxruntime_c_api.h | Select-Object -First 1
if ($capi) { $inc = $capi.DirectoryName } else { $inc = "$root\third_party\ort_include" }
Write-Output "WHEEL_OK include=$inc"

# 1b) DML 版 DLL 优先（存在则换装，含 DirectML.dll 与 providers_shared）
$dmldir = "$root\third_party\ort_dml"
$dmlDll = Get-ChildItem $dmldir -Recurse -Filter onnxruntime.dll -ErrorAction SilentlyContinue | Select-Object -First 1
if ($dmlDll) {
    foreach ($name in @('onnxruntime.dll', 'DirectML.dll', 'onnxruntime_providers_shared.dll')) {
        $f = Get-ChildItem $dmldir -Recurse -Filter $name | Where-Object { $_.FullName -notlike "$root\build\*" } | Select-Object -First 1
        if ($f) { Copy-Item $f.FullName "$root\build\" -Force }
    }
    Write-Output ("DML_DLL_OK " + ($dmlDll.Name))
} else {
    $dll = Get-ChildItem "$ortdir" -Recurse -Filter onnxruntime.dll | Select-Object -First 1
    if (-not $dll) { throw "onnxruntime.dll not found in wheel" }
    Copy-Item $dll.FullName "$root\build\onnxruntime.dll" -Force
}

# 2) Extract sqlite amalgamation
$sqlzip = "$root\third_party\sqlite\sqlite.zip"
$sqldir = "$root\third_party\sqlite\src"
if ((Test-Path $sqlzip) -and -not (Test-Path "$sqldir\sqlite3.c")) {
    Expand-Archive -Path $sqlzip -DestinationPath $sqldir -Force
}
$sqlite_c = Get-ChildItem "$sqldir" -Recurse -Filter sqlite3.c | Select-Object -First 1
if (-not $sqlite_c) { throw "sqlite3.c not found" }
$sqlite_inc = $sqlite_c.DirectoryName
Write-Output "SQLITE_OK $sqlite_inc"

# 3) Compile with VS2026 cl
$vsdevcmd = 'D:\vs2026\Common7\Tools\VsDevCmd.bat'
if (-not (Test-Path $vsdevcmd)) { throw "VsDevCmd.bat not found: $vsdevcmd" }
$nl = "$root\third_party\nlohmann"
$srcs = @('main','tokenizer','normalize','embedder','memory','retrieve','store','db','migrate','graph','lifecycle','forget','revive','cluster','server','resources','bm25') | ForEach-Object { "`"$root\src\$_.cpp`"" }
$srcs = "$srcs `"$($sqlite_c.FullName)`""
$cmd = "call `"$vsdevcmd`" -arch=x64 -host_arch=x64 >nul 2>&1 && cl /nologo /std:c++17 /EHsc /O2 /utf-8 /DSQLITE_OMIT_LOAD_EXTENSION /DSQLITE_DQS=0 /I`"$inc`" /I`"$nl`" /I`"$sqlite_inc`" $srcs /Fe:`"$root\build\shiguan.exe`" /link user32.lib"
Write-Output "CMD: $cmd"
cmd /c $cmd
if ($LASTEXITCODE -ne 0) { throw "build failed, exit=$LASTEXITCODE" }
Write-Output 'BUILD_OK'
