param([string]$ToolRoot = (Join-Path (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path 'work/toolchains'))
$ErrorActionPreference = 'Stop'
[Console]::InputEncoding = [System.Text.UTF8Encoding]::new($false)
[Console]::OutputEncoding = [System.Text.UTF8Encoding]::new($false)
$OutputEncoding = [System.Text.UTF8Encoding]::new($false)
$PSStyle.OutputRendering = 'PlainText'
New-Item -ItemType Directory -Force -Path $ToolRoot | Out-Null
$archive = Join-Path $ToolRoot 'android-ndk-r27c-windows.zip'
$destination = Join-Path $ToolRoot 'android-ndk-r27c'
if (-not (Test-Path -LiteralPath $archive)) {
    Invoke-WebRequest -Uri 'https://dl.google.com/android/repository/android-ndk-r27c-windows.zip' -OutFile $archive
}
$actual = (Get-FileHash -LiteralPath $archive -Algorithm SHA1).Hash.ToLowerInvariant()
if ($actual -ne 'ac5f7762764b1f15341094e148ad4f847d050c38') { throw "NDK SHA-1 mismatch: $actual" }
if (-not (Test-Path -LiteralPath $destination)) { Expand-Archive -LiteralPath $archive -DestinationPath $ToolRoot }
Get-FileHash -LiteralPath $archive -Algorithm SHA256
Get-Content -LiteralPath (Join-Path $destination 'source.properties')
