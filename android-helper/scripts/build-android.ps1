param([string]$Ndk = (Join-Path (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path 'work/toolchains/android-ndk-r27c'), [string]$Project = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path)
$ErrorActionPreference = 'Stop'
[Console]::InputEncoding = [System.Text.UTF8Encoding]::new($false)
[Console]::OutputEncoding = [System.Text.UTF8Encoding]::new($false)
$OutputEncoding = [System.Text.UTF8Encoding]::new($false)
$PSStyle.OutputRendering = 'PlainText'
$compiler = Join-Path $Ndk 'toolchains/llvm/prebuilt/windows-x86_64/bin/clang++.exe'
if (-not (Test-Path -LiteralPath $compiler)) { throw "NDK compiler missing: $compiler" }
$output = Join-Path $Project 'android-helper/build/android-arm64'
New-Item -ItemType Directory -Force -Path $output | Out-Null
$sources = @('android-helper/src/helper.cpp', 'android-helper/src/main.cpp', 'android-helper/tests/self_tests.cpp')
$arguments = @('--target=aarch64-linux-android29', '-std=c++20', '-O2', '-fPIE', '-pie', '-static-libstdc++', '-Wl,-z,max-page-size=16384', '-Wl,-z,common-page-size=16384', '-Wall', '-Wextra', '-Wpedantic', '-Werror', '-pthread', '-I', (Join-Path $Project 'android-helper/include'))
foreach ($source in $sources) { $arguments += (Join-Path $Project $source) }
$arguments += @('-o', (Join-Path $output 'perfcat-helper'))
& $compiler @arguments
if ($LASTEXITCODE -ne 0) { throw "helper compilation failed ($LASTEXITCODE)" }
$readelf = Join-Path $Ndk 'toolchains/llvm/prebuilt/windows-x86_64/bin/llvm-readelf.exe'
& $readelf -h (Join-Path $output 'perfcat-helper')
Get-FileHash -LiteralPath (Join-Path $output 'perfcat-helper') -Algorithm SHA256
& (Join-Path $Project 'packaging/Test-HelperElf.ps1') -Path (Join-Path $output 'perfcat-helper')
