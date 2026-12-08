param(
    [string]$OutputDirectory,
    [string]$NdkDirectory,
    [switch]$UseExistingBuild,
    [switch]$CreateZip,
    [switch]$Installer
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Package-Common.ps1')
. (Join-Path (Split-Path -Parent $PSScriptRoot) 'scripts/Enter-Toolchain.ps1')
$destination = Get-ReleaseDirectory $OutputDirectory
$logDirectory = Join-Path $perfcatRoot 'work/packaging'
New-Item -ItemType Directory -Path $logDirectory -Force | Out-Null
$logPath = Join-Path $logDirectory 'build-release.log'
$buildLock = [IO.File]::Open((Join-Path $logDirectory 'build-release.lock'),[IO.FileMode]::OpenOrCreate,[IO.FileAccess]::ReadWrite,[IO.FileShare]::None)
$transcribing = $false
try {
    Start-Transcript -LiteralPath $logPath -Force | Out-Null
    $transcribing = $true
    if (!$UseExistingBuild) {
        & npm ci --prefix (Join-Path $perfcatRoot 'frontend')
        if ($LASTEXITCODE -ne 0) { throw 'Frontend dependency install failed.' }
        & pwsh -NoLogo -NoProfile -File (Join-Path $perfcatRoot 'core/tools/build-windows.ps1')
        if ($LASTEXITCODE -ne 0) { throw 'Core build failed.' }
        if (!$NdkDirectory) { $NdkDirectory = Join-Path $perfcatRoot 'work/toolchains/android-ndk-r27c' }
        & pwsh -NoLogo -NoProfile -File (Join-Path $perfcatRoot 'android-helper/scripts/build-android.ps1') -Project $perfcatRoot -Ndk $NdkDirectory
        if ($LASTEXITCODE -ne 0) { throw 'Android helper build failed.' }
        & pwsh -NoLogo -NoProfile -File (Join-Path $perfcatRoot 'android-api/Build-AndroidApi.ps1')
        if ($LASTEXITCODE -ne 0) { throw 'Android API APK build failed.' }
        & npm run build --prefix (Join-Path $perfcatRoot 'frontend')
        if ($LASTEXITCODE -ne 0) { throw 'Frontend build failed.' }
        & pwsh -NoLogo -NoProfile -File (Join-Path $perfcatRoot 'scripts/Build-Desktop.ps1') -Mode release
        if ($LASTEXITCODE -ne 0) { throw 'Desktop production build failed.' }
    }
    & (Join-Path $PSScriptRoot 'Stage-Windows.ps1') -RefreshOwnedStage
    $installerPath = $null
    if ($Installer) {
        $applicationPath = [IO.Path]::GetFullPath((Join-Path $perfcatRoot 'desktop-shell/target/release/perfcat.exe'))
        if (Get-Process -Name perfcat -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $applicationPath }) { throw 'Close the development build before NSIS tags its executable.' }
        & npm ci --prefix (Join-Path $perfcatRoot 'desktop-shell')
        if ($LASTEXITCODE -ne 0) { throw 'Tauri CLI dependency install failed.' }
        Push-Location (Join-Path $perfcatRoot 'desktop-shell')
        try {
            & npm run tauri -- bundle --config ../packaging/tauri.release.conf.json
            if ($LASTEXITCODE -ne 0) { throw 'NSIS bundling failed.' }
        } finally { Pop-Location }
        # NSIS tags the application; the portable checksum covers that final file.
        & (Join-Path $PSScriptRoot 'Stage-Windows.ps1') -RefreshOwnedStage
        $version = (Get-Content -LiteralPath (Join-Path $perfcatRoot 'desktop-shell/tauri.conf.json') -Raw | ConvertFrom-Json).version
        $installerPath = Join-Path $perfcatRoot "desktop-shell/target/release/bundle/nsis/Perfcat_${version}_x64-setup.exe"
    }
    & (Join-Path $PSScriptRoot 'Publish-Windows.ps1') -OutputDirectory $destination -CreateZip:$CreateZip -InstallerPath $installerPath
} finally {
    if ($transcribing) { Stop-Transcript | Out-Null }
    $buildLock.Dispose()
}
Write-Output "Build log: $logPath"
