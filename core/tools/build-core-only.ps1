$ErrorActionPreference='Stop'
. (Join-Path $PSScriptRoot '../../scripts/Enter-Toolchain.ps1')
$repo=(Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
& cmake --build (Join-Path $repo 'build/windows') --target perfcat-core perfcat-core-tests -j 4
if($LASTEXITCODE -ne 0){exit $LASTEXITCODE}
& (Join-Path $repo 'build/windows/core/perfcat-core-tests.exe')
exit $LASTEXITCODE
