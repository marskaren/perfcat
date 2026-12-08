$ErrorActionPreference = 'Stop'
[Console]::InputEncoding = [Text.UTF8Encoding]::new($false)
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$OutputEncoding = [Console]::OutputEncoding
$PSStyle.OutputRendering = 'PlainText'

$repo = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$vendor = Join-Path $repo 'core/vendor'
$work = Join-Path $repo 'work'
New-Item -ItemType Directory -Force -Path $vendor | Out-Null
New-Item -ItemType Directory -Force -Path $work | Out-Null

function Assert-Sha256([string]$Path, [string]$Expected, [string]$Label) {
    $actual = (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($actual -ne $Expected.ToLowerInvariant()) {
        throw "$Label SHA256 mismatch: expected $Expected, got $actual"
    }
}

$coreDeps = Get-Content -LiteralPath (Join-Path $vendor 'dependencies.json') -Raw | ConvertFrom-Json
$exportDeps = Get-Content -LiteralPath (Join-Path $vendor 'export-dependencies.json') -Raw | ConvertFrom-Json

# 1. nlohmann/json
$jsonDep = $coreDeps | Where-Object { $_.name -eq 'nlohmann-json' }
$jsonPath = Join-Path $vendor 'json.hpp'
if (-not (Test-Path -LiteralPath $jsonPath)) {
    Write-Output "Downloading nlohmann-json $($jsonDep.version)..."
    Invoke-WebRequest -Uri $jsonDep.url -OutFile $jsonPath
}
Assert-Sha256 $jsonPath $jsonDep.sha256 'nlohmann-json'

# 2. SQLite amalgamation
$sqliteDep = $coreDeps | Where-Object { $_.name -eq 'sqlite' }
$sqliteZip = Join-Path $work "sqlite-amalgamation-$($sqliteDep.version).zip"
if (-not (Test-Path -LiteralPath (Join-Path $vendor 'sqlite3.c')) -or -not (Test-Path -LiteralPath (Join-Path $vendor 'sqlite3.h'))) {
    if (-not (Test-Path -LiteralPath $sqliteZip)) {
        Write-Output "Downloading sqlite $($sqliteDep.version)..."
        Invoke-WebRequest -Uri $sqliteDep.url -OutFile $sqliteZip
    }
    Assert-Sha256 $sqliteZip $sqliteDep.sha256 'sqlite'
    $sqliteExtract = Join-Path $work 'sqlite-source'
    if (Test-Path -LiteralPath $sqliteExtract) { Remove-Item -LiteralPath $sqliteExtract -Recurse -Force }
    Expand-Archive -LiteralPath $sqliteZip -DestinationPath $sqliteExtract -Force
    $sqliteDir = Get-ChildItem -LiteralPath $sqliteExtract -Directory | Select-Object -First 1
    Copy-Item -LiteralPath (Join-Path $sqliteDir.FullName 'sqlite3.c') -Destination $vendor -Force
    Copy-Item -LiteralPath (Join-Path $sqliteDir.FullName 'sqlite3.h') -Destination $vendor -Force
}

# 3. Export dependencies: zlib & libxlsxwriter
foreach ($dep in $exportDeps) {
    $targetDir = Join-Path $vendor $dep.name
    $sentinel = if ($dep.name -eq 'zlib') { Join-Path $targetDir 'zlib.h' } else { Join-Path $targetDir 'include/xlsxwriter.h' }
    if (Test-Path -LiteralPath $sentinel) { continue }

    $zipPath = Join-Path $work "$($dep.name)-$($dep.version).zip"
    if (-not (Test-Path -LiteralPath $zipPath)) {
        Write-Output "Downloading $($dep.name) $($dep.version)..."
        Invoke-WebRequest -Uri $dep.url -OutFile $zipPath
    }
    Assert-Sha256 $zipPath $dep.archive_sha256 $dep.name

    $extractDir = Join-Path $work "$($dep.name)-extract"
    if (Test-Path -LiteralPath $extractDir) { Remove-Item -LiteralPath $extractDir -Recurse -Force }
    Expand-Archive -LiteralPath $zipPath -DestinationPath $extractDir -Force
    $innerDir = Get-ChildItem -LiteralPath $extractDir -Directory | Select-Object -First 1
    if (Test-Path -LiteralPath $targetDir) { Remove-Item -LiteralPath $targetDir -Recurse -Force }
    Move-Item -LiteralPath $innerDir.FullName -Destination $targetDir
    Remove-Item -LiteralPath $extractDir -Recurse -Force
}

Write-Output 'All core and export source dependencies are ready.'
