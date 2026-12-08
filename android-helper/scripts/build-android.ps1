param([string]$Ndk = (Join-Path (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path 'work/toolchains/android-ndk-r27c'), [string]$Project = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path)
$ErrorActionPreference = 'Stop'
[Console]::InputEncoding = [System.Text.UTF8Encoding]::new($false)
[Console]::OutputEncoding = [System.Text.UTF8Encoding]::new($false)
$OutputEncoding = [System.Text.UTF8Encoding]::new($false)
$PSStyle.OutputRendering = 'PlainText'
$cxx = Join-Path $Ndk 'toolchains/llvm/prebuilt/windows-x86_64/bin/clang++.exe'
$cc = Join-Path $Ndk 'toolchains/llvm/prebuilt/windows-x86_64/bin/clang.exe'
if (-not (Test-Path -LiteralPath $cxx)) { throw "NDK C++ compiler missing: $cxx" }
if (-not (Test-Path -LiteralPath $cc)) { throw "NDK C compiler missing: $cc" }
$output = Join-Path $Project 'android-helper/build/android-arm64'
$objDir = Join-Path $output 'obj'
New-Item -ItemType Directory -Force -Path $objDir | Out-Null

$cSources = @('android-helper/c_agent/binder_dump.c', 'android-helper/c_agent/frame_stream.c')
$cxxSources = @('android-helper/src/helper.cpp', 'android-helper/src/main.cpp')
$cxxDefs = @()
if (Test-Path -LiteralPath (Join-Path $Project 'android-helper/tests/self_tests.cpp')) {
    $cxxSources += 'android-helper/tests/self_tests.cpp'
    $cxxDefs += '-DPERFCAT_HAS_SELF_TESTS=1'
}
$objs = @()

foreach ($src in $cSources) {
    $obj = Join-Path $objDir ([IO.Path]::GetFileNameWithoutExtension($src) + '.o')
    $cArgs = @('--target=aarch64-linux-android29', '-std=c11', '-Oz', '-ffunction-sections', '-fdata-sections', '-fvisibility=hidden', '-flto', '-fPIE', '-Wall', '-Wextra', '-Wpedantic', '-Werror', '-I', (Join-Path $Project 'android-helper/c_agent'), '-c', (Join-Path $Project $src), '-o', $obj)
    & $cc @cArgs
    if ($LASTEXITCODE -ne 0) { throw "C compilation failed for $src ($LASTEXITCODE)" }
    $objs += $obj
}

foreach ($src in $cxxSources) {
    $obj = Join-Path $objDir ([IO.Path]::GetFileNameWithoutExtension($src) + '.o')
    $cxxArgs = @('--target=aarch64-linux-android29', '-std=c++20', '-Oz', '-ffunction-sections', '-fdata-sections', '-fvisibility=hidden', '-flto', '-fPIE', '-Wall', '-Wextra', '-Wpedantic', '-Werror') + $cxxDefs + @('-I', (Join-Path $Project 'android-helper/include'), '-c', (Join-Path $Project $src), '-o', $obj)
    & $cxx @cxxArgs
    if ($LASTEXITCODE -ne 0) { throw "C++ compilation failed for $src ($LASTEXITCODE)" }
    $objs += $obj
}

$outBin = Join-Path $output 'perfcat-helper'
$linkArgs = @('--target=aarch64-linux-android29', '-Oz', '-flto', '-fuse-ld=lld', '-fPIE', '-pie', '-static-libstdc++', '-pthread', '-ldl', '-Wl,--gc-sections', '-Wl,--icf=all', '-Wl,--exclude-libs,ALL', '-Wl,-z,max-page-size=16384', '-Wl,-z,common-page-size=16384', '-s') + $objs + @('-o', $outBin)
& $cxx @linkArgs
if ($LASTEXITCODE -ne 0) { throw "helper link failed ($LASTEXITCODE)" }
Remove-Item -LiteralPath $objDir -Recurse -Force -ErrorAction SilentlyContinue

$sizeBytes = (Get-Item -LiteralPath $outBin).Length
Write-Output ("HELPER_ELF_BYTES={0} ({1:N1} KB)" -f $sizeBytes, ($sizeBytes / 1024.0))
if ($sizeBytes -gt 900 * 1024) { throw "helper ELF exceeds 900 KB budget: $sizeBytes bytes" }

$readelf = Join-Path $Ndk 'toolchains/llvm/prebuilt/windows-x86_64/bin/llvm-readelf.exe'
& $readelf -h $outBin
Get-FileHash -LiteralPath $outBin -Algorithm SHA256
$testElf = Join-Path $Project 'packaging/Test-HelperElf.ps1'
if (Test-Path -LiteralPath $testElf) {
    & $testElf -Path $outBin
}
