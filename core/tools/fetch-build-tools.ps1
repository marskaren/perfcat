$ErrorActionPreference='Stop'
[Console]::InputEncoding=[System.Text.UTF8Encoding]::new($false)
[Console]::OutputEncoding=[System.Text.UTF8Encoding]::new($false)
$OutputEncoding=[Console]::OutputEncoding
$PSStyle.OutputRendering='PlainText'
$repo=(Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$dir=Join-Path $repo 'work/toolchains'
$zip=Join-Path $dir 'cmake-3.30.5-windows-x86_64.zip'
if(-not(Test-Path $zip)){Invoke-WebRequest 'https://github.com/Kitware/CMake/releases/download/v3.30.5/cmake-3.30.5-windows-x86_64.zip' -OutFile $zip}
$hashFile=Join-Path $dir 'cmake-3.30.5-SHA-256.txt'
if(-not(Test-Path $hashFile)){Invoke-WebRequest 'https://github.com/Kitware/CMake/releases/download/v3.30.5/cmake-3.30.5-SHA-256.txt' -OutFile $hashFile}
$expected=((Get-Content $hashFile | Select-String 'cmake-3.30.5-windows-x86_64.zip').Line -split '\s+')[0]
if((Get-FileHash $zip).Hash.ToLowerInvariant() -ne $expected){throw 'CMake hash mismatch'}
if(-not(Test-Path (Join-Path $dir 'cmake-3.30.5-windows-x86_64/bin/cmake.exe'))){Expand-Archive $zip -DestinationPath $dir -Force}
Write-Output 'CMake 3.30.5 ready'
