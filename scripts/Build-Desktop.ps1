param([ValidateSet('test','check','debug','release','lock','fetch')][string]$Mode = 'debug')
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Enter-Toolchain.ps1')
Push-Location (Join-Path $perfcatRoot 'desktop-shell')
try {
    switch ($Mode) {
        'test' { & cargo test --locked --no-default-features --features test-fixture }
        'check' { & cargo check --locked }
        'debug' { & cargo build --locked --features custom-protocol }
        'release' { & cargo build --locked --release --features custom-protocol }
        'lock' { & cargo generate-lockfile }
        'fetch' { & cargo fetch --locked }
    }
    if ($LASTEXITCODE -ne 0) { throw "Rust $Mode failed with exit code $LASTEXITCODE" }
} finally { Pop-Location }
