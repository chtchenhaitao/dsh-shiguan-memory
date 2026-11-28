$ErrorActionPreference = 'Stop'
$root = 'D:\deepseek\shiguan'
New-Item -ItemType Directory -Force -Path "$root\build" | Out-Null

# DML DLLs already in build\; no re-copy needed (engine running may lock exe only)
$vsdevcmd = 'D:\vs2026\Common7\Tools\VsDevCmd.bat'
if (-not (Test-Path $vsdevcmd)) { throw "VsDevCmd.bat not found" }
$inc = "$root\third_party\ort_include"
$nl = "$root\third_party\nlohmann"
$sqlite_inc = Get-ChildItem "$root\third_party\sqlite\src" -Recurse -Filter sqlite3.c | Select-Object -First 1 | ForEach-Object { $_.DirectoryName }
$srcs = @('main','tokenizer','normalize','embedder','memory','retrieve','store','db','migrate','graph','lifecycle','forget','revive','cluster','server','resources','bm25') | ForEach-Object { "`"$root\src\$_.cpp`"" }
$srcs = "$srcs `"$sqlite_inc\sqlite3.c`""
# Build to temp name, then swap (running daemon locks old exe; rename is allowed)
$cmd = "call `"$vsdevcmd`" -arch=x64 -host_arch=x64 >nul 2>&1 && cl /nologo /std:c++17 /EHsc /O2 /utf-8 /DSQLITE_OMIT_LOAD_EXTENSION /DSQLITE_DQS=0 /I`"$inc`" /I`"$nl`" /I`"$sqlite_inc`" $srcs /Fe:`"$root\build\shiguan_new.exe`" /link user32.lib"
Write-Output "CMD: $cmd"
cmd /c $cmd
if ($LASTEXITCODE -ne 0) { throw "build failed, exit=$LASTEXITCODE" }
# Rename old exe to a timestamped name (rename works while a daemon runs it),
# then place the fresh build under the canonical name.
$stamp = Get-Date -Format 'yyyyMMddHHmmss'
Move-Item -Force "$root\build\shiguan.exe" "$root\build\shiguan_$stamp.exe"
Move-Item -Force "$root\build\shiguan_new.exe" "$root\build\shiguan.exe"
Write-Output 'SWAP_OK'
