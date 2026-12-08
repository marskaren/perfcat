# Dot-source this file in PowerShell 7. Changes affect this process only.
[Console]::InputEncoding = [System.Text.UTF8Encoding]::new($false)
[Console]::OutputEncoding = [System.Text.UTF8Encoding]::new($false)
$OutputEncoding = [Console]::OutputEncoding
$PSStyle.OutputRendering = 'PlainText'
$perfcatRoot = Split-Path -Parent $PSScriptRoot
$perfcatTools = Join-Path $perfcatRoot 'work\toolchains'
$perfcatRustBin = Join-Path $perfcatTools 'rust\bin'
if (Test-Path -LiteralPath (Join-Path $perfcatRustBin 'rustc.exe')) {
    $env:CARGO_HOME = Join-Path $perfcatRoot 'work\cargo-home'
    $env:RUSTC = Join-Path $perfcatRustBin 'rustc.exe'
    if (Test-Path -LiteralPath (Join-Path $perfcatRustBin 'rustdoc.exe')) { $env:RUSTDOC = Join-Path $perfcatRustBin 'rustdoc.exe' }
}
# Without the optional local toolchain, preserve the caller's official Rust and
# Developer PowerShell environment. Never point it at nonexistent work/ files.
$perfcatToolPaths = @($perfcatRustBin,(Join-Path $perfcatTools 'cmake\bin'),(Join-Path $perfcatTools 'ninja')) | Where-Object { Test-Path -LiteralPath $_ -PathType Container }
if ($perfcatToolPaths) { $env:PATH = ($perfcatToolPaths -join ';') + ';' + $env:PATH }
$perfcatMsvcRoot = Join-Path $perfcatTools 'msvc'
if ((Test-Path -LiteralPath (Join-Path $perfcatMsvcRoot 'VC\Tools\MSVC')) -and (Test-Path -LiteralPath (Join-Path $perfcatMsvcRoot 'Windows Kits\10\Lib'))) {
    $perfcatVc = Get-ChildItem -LiteralPath (Join-Path $perfcatMsvcRoot 'VC\Tools\MSVC') -Directory | Sort-Object Name -Descending | Select-Object -First 1
    $perfcatSdk = Get-ChildItem -LiteralPath (Join-Path $perfcatMsvcRoot 'Windows Kits\10\Lib') -Directory | Sort-Object Name -Descending | Select-Object -First 1
    $env:VCToolsInstallDir = $perfcatVc.FullName + '\'
    $env:VCToolsVersion = $perfcatVc.Name
    $env:WindowsSdkDir = Join-Path $perfcatMsvcRoot 'Windows Kits\10\'
    $env:WindowsSDKVersion = $perfcatSdk.Name + '\'
    $env:VSCMD_ARG_HOST_ARCH = 'x64'
    $env:VSCMD_ARG_TGT_ARCH = 'x64'
    $env:INCLUDE = $perfcatVc.FullName + '\include;' + $env:WindowsSdkDir + 'Include\' + $perfcatSdk.Name + '\ucrt;' + $env:WindowsSdkDir + 'Include\' + $perfcatSdk.Name + '\shared;' + $env:WindowsSdkDir + 'Include\' + $perfcatSdk.Name + '\um;' + $env:WindowsSdkDir + 'Include\' + $perfcatSdk.Name + '\winrt'
    $env:LIB = $perfcatVc.FullName + '\lib\x64;' + $perfcatSdk.FullName + '\ucrt\x64;' + $perfcatSdk.FullName + '\um\x64'
    $env:PATH = $perfcatVc.FullName + '\bin\Hostx64\x64;' + $env:WindowsSdkDir + 'bin\' + $perfcatSdk.Name + '\x64;' + $env:PATH
}
