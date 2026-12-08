param([switch]$UseExistingProductionBinary, [string]$OutputDirectory)
$ErrorActionPreference = 'Stop'
# Compatibility entry point: all final delivery goes through one publisher.
& (Join-Path $PSScriptRoot 'Build-Release.ps1') -OutputDirectory $OutputDirectory -UseExistingBuild:$UseExistingProductionBinary -Installer -CreateZip
