param([Parameter(Mandatory=$true)][ValidateSet('storycam-ui','qs-daemon')][string]$Bin)
$ErrorActionPreference = 'Stop'
$ROOT = Split-Path -Parent $PSScriptRoot
$project = Join-Path $ROOT 'experimental\slint-desktop'
if (-not (Test-Path 'C:\zig\zig.exe')) { throw 'Zig 0.13 must be installed at C:\zig\zig.exe' }
if (-not (Test-Path 'C:\zig\zl.exe')) {
    & 'C:\zig\zig.exe' cc -O2 -o 'C:\zig\zl.exe' "$project\tools\zl.c"
    if ($LASTEXITCODE -ne 0) { throw 'Failed to build Zig linker wrapper' }
}
Push-Location "$project\ui-rs"
try {
    & cargo build --locked --release --target aarch64-unknown-linux-gnu --bin $Bin
    if ($LASTEXITCODE -ne 0) { throw "Cargo failed: $Bin ($LASTEXITCODE)" }
} finally { Pop-Location }
New-Item -ItemType Directory -Force "$ROOT\dist" | Out-Null
Copy-Item "C:\bt\aarch64-unknown-linux-gnu\release\$Bin" "$ROOT\dist\$Bin" -Force
Write-Host "Built dist\$Bin"
