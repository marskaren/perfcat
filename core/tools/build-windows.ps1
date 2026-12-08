param([switch]$WithoutExport)
$ErrorActionPreference='Stop'
. (Join-Path $PSScriptRoot '../../scripts/Enter-Toolchain.ps1')
$repo=(Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$export=if($WithoutExport){'OFF'}else{'ON'}
if(!$WithoutExport){
    & pwsh -NoLogo -NoProfile -File (Join-Path $PSScriptRoot 'Build-ReportAnalysis.ps1')
    if($LASTEXITCODE -ne 0){exit $LASTEXITCODE}
    & node (Join-Path $repo 'frontend/scripts/build-report.mjs')
    if($LASTEXITCODE -ne 0){exit $LASTEXITCODE}
}
& cmake -S $repo -B (Join-Path $repo 'build/windows') -G Ninja '-DCMAKE_BUILD_TYPE=Release' "-DPERFCAT_BUILD_EXPORT=$export"
if($LASTEXITCODE -ne 0){exit $LASTEXITCODE}
& cmake --build (Join-Path $repo 'build/windows') -j 4
exit $LASTEXITCODE
