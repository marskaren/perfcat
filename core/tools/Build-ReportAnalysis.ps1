param([switch]$NativeOnly)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '../../scripts/Enter-Toolchain.ps1')
$reportRoot = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$reportSource = Join-Path $reportRoot 'core/report-analysis'
$reportNative = Join-Path $reportRoot 'build/report-analysis-native'
& cmake -S $reportSource -B $reportNative -G Ninja -DCMAKE_BUILD_TYPE=Release
if ($LASTEXITCODE -ne 0) { throw 'Native configure failed' }
& cmake --build $reportNative -j 4
if ($LASTEXITCODE -ne 0) { throw 'Native build failed' }
if ($NativeOnly) { exit 0 }
$reportSdk = Join-Path $reportRoot 'work/toolchains/emsdk'
$reportVersion = (Get-Content (Join-Path $reportSdk 'upstream/emscripten/emscripten-version.txt') -Raw).Trim().Trim('"')
if ($reportVersion -ne '4.0.21') { throw 'Emscripten 4.0.21 is required (see report-toolchain.lock.json)' }
$env:EM_CONFIG = Join-Path $reportSdk '.emscripten'
$env:EMSDK = $reportSdk
$env:EMSDK_PYTHON = Join-Path $reportSdk 'python/3.13.3_64bit/python.exe'
$env:EMSDK_NODE = Join-Path $reportSdk 'node/24.19.0_64bit/node.exe'
$env:PATH = (Join-Path $reportSdk 'upstream/emscripten') + ';' + $env:PATH
$reportWasm = Join-Path $reportRoot 'build/report-analysis-wasm'
$reportToolchain = Join-Path $reportSdk 'upstream/emscripten/cmake/Modules/Platform/Emscripten.cmake'
& cmake -S $reportSource -B $reportWasm -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_TOOLCHAIN_FILE=$reportToolchain"
if ($LASTEXITCODE -ne 0) { throw 'WASM configure failed' }
& cmake --build $reportWasm -j 4
if ($LASTEXITCODE -ne 0) { throw 'WASM build failed' }
$reportOutputs = @('report-analysis.js', 'report-analysis.wasm') | ForEach-Object {
    $reportFile = Get-Item -LiteralPath (Join-Path $reportWasm $_)
    @{path=$reportFile.Name; bytes=$reportFile.Length; sha256=(Get-FileHash -LiteralPath $reportFile.FullName -Algorithm SHA256).Hash.ToLowerInvariant()}
}
@{emscripten=$reportVersion; built_at=[DateTimeOffset]::Now.ToString('o'); outputs=$reportOutputs} |
    ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $reportWasm 'build-manifest.json') -Encoding utf8
