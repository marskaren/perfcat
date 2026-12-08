param(
    [string]$CorePath,
    [string]$ExportWorkerPath,
    [string]$ArchiveWorkerPath,
    [string]$HelperPath,
    [string]$AdbPath,
    [string]$ShellPath,
    [switch]$RefreshOwnedStage
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Package-Common.ps1')
. (Join-Path (Split-Path -Parent $PSScriptRoot) 'scripts\Enter-Toolchain.ps1')
function Resolve-Candidate([string]$Explicit, [string[]]$Candidates) {
    if ($Explicit) { $Candidates = @($Explicit) }
    foreach ($candidate in $Candidates) { if (Test-Path -LiteralPath $candidate -PathType Leaf) { return (Resolve-Path -LiteralPath $candidate).Path } }
    throw ('Required build artifact is missing: ' + ($Candidates -join ', '))
}
$core = Resolve-Candidate $CorePath @((Join-Path $perfcatRoot 'build\windows\core\perfcat-core.exe'),(Join-Path $perfcatRoot 'build\core\perfcat-core.exe'),(Join-Path $perfcatRoot 'build\core\Release\perfcat-core.exe'))
$worker = Resolve-Candidate $ExportWorkerPath @((Join-Path $perfcatRoot 'build\windows\core\perfcat-export-worker.exe'),(Join-Path $perfcatRoot 'build\core\perfcat-export-worker.exe'),(Join-Path $perfcatRoot 'build\core\Release\perfcat-export-worker.exe'),(Join-Path $perfcatRoot 'build\perfcat-export-worker.exe'))
$archiveWorker = Resolve-Candidate $ArchiveWorkerPath @((Join-Path $perfcatRoot 'build\windows\core\perfcat-archive-worker.exe'))
$helper = Resolve-Candidate $HelperPath @((Join-Path $perfcatRoot 'android-helper\build\android-arm64\perfcat-helper'),(Join-Path $perfcatRoot 'build\android-helper\perfcat-helper'),(Join-Path $perfcatRoot 'android-helper\build-android\perfcat-helper'))
$shell = Resolve-Candidate $ShellPath @((Join-Path $perfcatRoot 'desktop-shell\target\release\perfcat.exe'))
if (!$AdbPath) { $AdbPath = (Get-Command adb.exe -ErrorAction Stop).Source }
$adb = Resolve-Candidate $AdbPath @()
$adbDir = Split-Path -Parent $adb
$stage = Join-Path $PSScriptRoot 'stage'
$owned = [System.IO.Path]::GetFullPath($stage)
if (!$owned.StartsWith([System.IO.Path]::GetFullPath($PSScriptRoot) + [System.IO.Path]::DirectorySeparatorChar,[System.StringComparison]::OrdinalIgnoreCase)) { throw 'Stage target escaped packaging root' }
if (Test-Path -LiteralPath $stage) {
    if (!$RefreshOwnedStage) { throw 'Staging directory already exists; use -RefreshOwnedStage only for this tool-owned candidate.' }
    $existingManifest = Get-Content -LiteralPath (Join-Path $stage 'build-manifest.json') -Raw | ConvertFrom-Json
    if ($existingManifest.product -ne 'Perfcat' -or $existingManifest.build_status -ne 'development_candidate_not_release_accepted') { throw 'Refusing to overwrite unrecognized staging ownership' }
    $null = Get-PackagePath $PSScriptRoot 'stage'
    foreach ($item in Get-ChildItem -LiteralPath $stage -Force -Recurse) {
        $null = Get-PackagePath $stage ([IO.Path]::GetRelativePath($stage,$item.FullName))
    }
    # Recreate the owned intermediate directory so stale files never enter a bundle.
    Remove-Item -LiteralPath $owned -Recurse -Force
}
foreach ($subdir in @('bin','platform-tools','android')) { New-Item -ItemType Directory -Path (Join-Path $stage $subdir) -Force | Out-Null }
# Ownership marker lets the next build recover an interrupted stage.
@{product='Perfcat';build_status='development_candidate_not_release_accepted'} | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $stage 'build-manifest.json') -Encoding utf8
Copy-Item -LiteralPath $core -Destination (Join-Path $stage 'bin\perfcat-core.exe')
Copy-Item -LiteralPath $worker -Destination (Join-Path $stage 'bin\perfcat-export-worker.exe')
Copy-Item -LiteralPath $archiveWorker -Destination (Join-Path $stage 'bin\perfcat-archive-worker.exe')
Copy-Item -LiteralPath $helper -Destination (Join-Path $stage 'android\perfcat-helper')
$apiApk = Resolve-Candidate '' @((Join-Path (Split-Path -Parent $helper) 'perfcat-battery.apk'))
Copy-Item -LiteralPath $apiApk -Destination (Join-Path $stage 'android\perfcat-battery.apk')
& (Join-Path $PSScriptRoot 'Test-HelperElf.ps1') -Path (Join-Path $stage 'android\perfcat-helper')
Copy-Item -LiteralPath $shell -Destination (Join-Path $stage 'perfcat.exe')
Copy-Item -LiteralPath $adb -Destination (Join-Path $stage 'platform-tools\adb.exe')
foreach ($dll in @('AdbWinApi.dll','AdbWinUsbApi.dll')) { Copy-Item -LiteralPath (Join-Path $adbDir $dll) -Destination (Join-Path $stage ('platform-tools\'+$dll)) }
foreach ($notice in @('NOTICE.txt','source.properties')) { if (Test-Path -LiteralPath (Join-Path $adbDir $notice)) { Copy-Item -LiteralPath (Join-Path $adbDir $notice) -Destination (Join-Path $stage ('platform-tools\'+$notice)) } }
Copy-Item -LiteralPath (Join-Path $PSScriptRoot '使用说明.txt') -Destination (Join-Path $stage '使用说明.txt')
Write-PackageManifest $stage
$null = Read-PackageManifest $stage
Write-Output "Prepared candidate: $stage"
