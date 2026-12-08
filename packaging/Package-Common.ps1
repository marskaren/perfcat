[Console]::InputEncoding = [System.Text.UTF8Encoding]::new($false)
[Console]::OutputEncoding = [System.Text.UTF8Encoding]::new($false)
$OutputEncoding = [Console]::OutputEncoding
$PSStyle.OutputRendering = 'PlainText'

function Get-ReleaseDirectory([string]$Directory) {
    if (!$Directory) {
        $Directory = (Get-Content -LiteralPath (Join-Path $PSScriptRoot 'release-config.json') -Raw | ConvertFrom-Json).output_directory
    }
    $full = [IO.Path]::GetFullPath($Directory).TrimEnd('\','/')
    if (!$full -or $full -eq [IO.Path]::GetPathRoot($full).TrimEnd('\','/')) { throw 'A drive root cannot be a release directory.' }
    return $full
}

# Validate every destination before writes/deletes, including junction ancestors.
function Get-PackagePath([string]$Root, [string]$Relative) {
    if ([IO.Path]::IsPathRooted($Relative) -or $Relative -match '(^|[\\/])(\.{1,2}|\.svn|\.git)([\\/]|$)' -or $Relative.Contains(':')) { throw "Unsafe package path: $Relative" }
    $base = [IO.Path]::GetFullPath($Root).TrimEnd('\','/')
    $full = [IO.Path]::GetFullPath((Join-Path $base $Relative))
    if (!$full.StartsWith($base + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) { throw "Package path escaped root: $Relative" }
    $cursor = $full
    while ($cursor) {
        if (Test-Path -LiteralPath $cursor) {
            if ((Get-Item -Force -LiteralPath $cursor).Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Package path contains a link/junction: $cursor" }
        }
        $cursor = Split-Path -Parent $cursor
    }
    return $full
}

function Test-PackageFile([string]$Relative, [switch]$AllowLegacyLicenses) {
    $path = $Relative.Replace('\','/')
    if ($path -in @('perfcat.exe','使用说明.txt','bin/perfcat-core.exe','bin/perfcat-export-worker.exe','bin/perfcat-archive-worker.exe','android/perfcat-helper','android/perfcat-battery.apk','platform-tools/adb.exe','platform-tools/AdbWinApi.dll','platform-tools/AdbWinUsbApi.dll','platform-tools/NOTICE.txt','platform-tools/source.properties')) { return $true }
    # Old manifests may own license files that must be retired during an update.
    # New stages and manifests never accept or require this directory.
    return $AllowLegacyLicenses -and $path.StartsWith('licenses/') -and $path -notmatch '(^|/)\.|\.(log|jsonl|pdb|tmp|sqlite|db|dmp|exe|dll)$'
}

function Write-PackageManifest([string]$Directory) {
    $files = @(Get-ChildItem -LiteralPath $Directory -File -Recurse | Where-Object Name -ne 'build-manifest.json' | Sort-Object FullName | ForEach-Object {
        $relative = [IO.Path]::GetRelativePath($Directory,$_.FullName).Replace('\','/')
        $null = Get-PackagePath $Directory $relative
        if (!(Test-PackageFile $relative)) { throw "Unexpected delivery file: $relative" }
        [ordered]@{path=$relative;bytes=$_.Length;sha256=(Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant()}
    })
    # No timestamps or machine paths: unchanged inputs produce an unchanged manifest.
    $version = (Get-Content -LiteralPath (Join-Path $PSScriptRoot '../desktop-shell/tauri.conf.json') -Raw | ConvertFrom-Json).version
    $reportContract = & (Join-Path $Directory 'bin/perfcat-export-worker.exe') --report-contract | ConvertFrom-Json
    if ($LASTEXITCODE -ne 0 -or $reportContract.analysis_format -ne 'perfcat-report-analysis-v1') { throw 'The export worker has no verified offline report contract.' }
    [ordered]@{product='Perfcat';version=$version;requirements_version='1.2';manifest_scope='all_runtime_files';build_status='development_candidate_not_release_accepted';target='windows-x86_64';report_analysis=$reportContract;files=$files} |
        ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $Directory 'build-manifest.json') -Encoding utf8
}

function Read-PackageManifest([string]$Directory) {
    $manifestPath = Get-PackagePath $Directory 'build-manifest.json'
    $manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
    if ($manifest.product -ne 'Perfcat' -or $manifest.manifest_scope -ne 'all_runtime_files') { throw 'Unrecognized release manifest. Use a clean stage from Stage-Windows.ps1.' }
    $seen = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($entry in $manifest.files) {
        $path = Get-PackagePath $Directory $entry.path
        if (!(Test-PackageFile $entry.path) -or !$seen.Add($entry.path.Replace('\','/'))) { throw "Invalid/duplicate delivery entry: $($entry.path)" }
        if (!(Test-Path -LiteralPath $path -PathType Leaf) -or (Get-Item -LiteralPath $path).Length -ne $entry.bytes -or (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash -ne $entry.sha256) { throw "Delivery checksum mismatch: $($entry.path)" }
    }
    foreach ($required in @('perfcat.exe','使用说明.txt','bin/perfcat-core.exe','bin/perfcat-export-worker.exe','bin/perfcat-archive-worker.exe','android/perfcat-helper','platform-tools/adb.exe','platform-tools/AdbWinApi.dll','platform-tools/AdbWinUsbApi.dll','platform-tools/NOTICE.txt')) {
        if (!$seen.Contains($required)) { throw "Required delivery file is missing: $required" }
    }
    return $manifest
}
