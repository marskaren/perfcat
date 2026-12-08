param(
    [string]$StagePath = (Join-Path $PSScriptRoot 'stage'),
    [string]$OutputDirectory,
    [switch]$CreateZip,
    [string]$InstallerPath
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Package-Common.ps1')
$stage = [IO.Path]::GetFullPath($StagePath).TrimEnd('\','/')
$destination = Get-ReleaseDirectory $OutputDirectory
if ($stage -eq $destination -or $destination.StartsWith($stage + '\',[StringComparison]::OrdinalIgnoreCase) -or $stage.StartsWith($destination + '\',[StringComparison]::OrdinalIgnoreCase)) { throw 'Stage and release directories must be separate.' }
$manifest = Read-PackageManifest $stage
# Reject unlisted files, even when someone has run the application in the stage.
$paths = @($manifest.files.path) + @('build-manifest.json')
foreach ($file in Get-ChildItem -LiteralPath $stage -Force -File -Recurse) {
    $relative = [IO.Path]::GetRelativePath($stage,$file.FullName).Replace('\','/')
    if ($relative -notin $paths) { throw "Unlisted staging file: $relative" }
}
$manifestTarget = Get-PackagePath $destination 'build-manifest.json'
$oldPaths = @()
if (Test-Path -LiteralPath $manifestTarget) {
    $oldManifest = Get-Content -LiteralPath $manifestTarget -Raw | ConvertFrom-Json
    if ($oldManifest.product -ne 'Perfcat' -or $oldManifest.manifest_scope -ne 'all_runtime_files') { throw 'Refusing to overwrite an unrecognized release directory.' }
    foreach ($entry in $oldManifest.files) {
        $null = Get-PackagePath $destination $entry.path
        if (!(Test-PackageFile $entry.path -AllowLegacyLicenses)) { throw "Unsafe old manifest entry: $($entry.path)" }
    }
    $oldPaths = @($oldManifest.files.path) + @('build-manifest.json')
}
$zipName = 'Perfcat_windows-x64-portable.zip'
$installerName = 'Perfcat_windows-x64-setup.exe'
$reserved = @($zipName,$installerName)
$touched = @($paths + $oldPaths + $reserved | Sort-Object -Unique)
foreach ($relative in $touched) {
    $target = Get-PackagePath $destination $relative
    if (Test-Path -LiteralPath $target) {
        if (!$oldPaths.Count) { throw "Destination contains unowned delivery file: $target" }
        # Preflight all files before changing anything. Never stop a running app.
        $handle = [IO.File]::Open($target,[IO.FileMode]::Open,[IO.FileAccess]::ReadWrite,[IO.FileShare]::None)
        $handle.Dispose()
    }
}
if ($InstallerPath -and !(Test-Path -LiteralPath $InstallerPath -PathType Leaf)) { throw "Installer missing: $InstallerPath" }

function Copy-ChangedFile([string]$Source, [string]$Target) {
    if ((Test-Path -LiteralPath $Target -PathType Leaf) -and (Get-FileHash -LiteralPath $Source).Hash -eq (Get-FileHash -LiteralPath $Target).Hash) { return }
    New-Item -ItemType Directory -Path (Split-Path -Parent $Target) -Force | Out-Null
    Copy-Item -LiteralPath $Source -Destination $Target -Force
}

$zipPath = $null
if ($CreateZip) {
    $work = Join-Path $PSScriptRoot '../work/packaging'
    New-Item -ItemType Directory -Path $work -Force | Out-Null
    $zipPath = Join-Path $work ('portable-' + [Guid]::NewGuid().ToString('N') + '.zip')
    $zip = [IO.Compression.ZipFile]::Open($zipPath,[IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($relative in ($paths | Sort-Object)) {
            $entry = $zip.CreateEntry($relative,[IO.Compression.CompressionLevel]::Optimal)
            $entry.LastWriteTime = [DateTimeOffset]::new(2000,1,1,0,0,0,[TimeSpan]::Zero)
            $inputStream = [IO.File]::OpenRead((Get-PackagePath $stage $relative))
            $outputStream = $entry.Open()
            try { $inputStream.CopyTo($outputStream) } finally { $outputStream.Dispose(); $inputStream.Dispose() }
        }
    } finally { $zip.Dispose() }
}
try {
    foreach ($relative in $manifest.files.path) { Copy-ChangedFile (Get-PackagePath $stage $relative) (Get-PackagePath $destination $relative) }
    foreach ($relative in $oldPaths) {
        if ($relative -notin $paths) {
            $obsolete = Get-PackagePath $destination $relative
            if (Test-Path -LiteralPath $obsolete) { Remove-Item -LiteralPath $obsolete -Force }
            # Remove only empty ancestors of obsolete owned files. Never recurse
            # through user files or SVN metadata when retiring old license trees.
            $parent = Split-Path -Parent $obsolete
            while ($parent -and $parent -ne $destination) {
                $parent = Get-PackagePath $destination ([IO.Path]::GetRelativePath($destination,$parent))
                if (!(Test-Path -LiteralPath $parent)) { $parent = Split-Path -Parent $parent; continue }
                if (@(Get-ChildItem -LiteralPath $parent -Force).Count) { break }
                Remove-Item -LiteralPath $parent -Force
                $parent = Split-Path -Parent $parent
            }
        }
    }
    # Remove owned optional artifacts when omitted, so an old installer cannot
    # accidentally accompany a newer portable application.
    foreach ($pair in @(@($zipPath,$zipName),@($InstallerPath,$installerName))) {
        $target = Get-PackagePath $destination $pair[1]
        if ($pair[0]) { Copy-ChangedFile $pair[0] $target }
        elseif (Test-Path -LiteralPath $target) { Remove-Item -LiteralPath $target -Force }
    }
    Copy-ChangedFile (Join-Path $stage 'build-manifest.json') $manifestTarget
    $null = Read-PackageManifest $destination
} finally {
    if ($zipPath -and (Test-Path -LiteralPath $zipPath)) { Remove-Item -LiteralPath $zipPath -Force }
}
Write-Output "Published PerfCat: $destination"
