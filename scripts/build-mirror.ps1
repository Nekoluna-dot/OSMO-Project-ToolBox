param([switch]$Private)
$ErrorActionPreference = 'Stop'
$ROOT = Split-Path -Parent $PSScriptRoot
$ZIG = if ($env:ZIG) { $env:ZIG } else { "$ROOT\tools\zig-windows-x86_64-0.13.0\zig.exe" }
New-Item -ItemType Directory -Force "$ROOT\dist" | Out-Null
$name = if ($Private) { 'storycam-dp-private' } else { 'storycam-mirror' }
[string[]]$defines = @()
if (-not $Private) { $defines = @('-DXDG_SHELL_STANDARD') }
$out = "$ROOT\dist\$name"
$tmp = "$out.building"
try {
    & $ZIG cc -target aarch64-linux-gnu.2.35 -O2 -Wall -Wextra @defines `
        -I "$ROOT\sysroot\wl\usr\include" -I "$ROOT\sysroot\gbm" -I "$ROOT\tools" `
        "$ROOT\src\external_display\mirror.c" "$ROOT\tools\xdg_shell_min.c" `
        "$ROOT\sysroot\lib\libwayland-client.so.0.20.0" "$ROOT\sysroot\lib\libgbm.so.1.0.0" '-Wl,--allow-shlib-undefined' `
        -o $tmp
    if ($LASTEXITCODE -ne 0) { throw "mirror build failed ($LASTEXITCODE); do not deploy old artifacts" }
    Move-Item -Force $tmp $out
    Get-FileHash -Algorithm SHA256 $out
    Write-Host "Built $out (experimental; not a working mirror)"
} finally {
    if (Test-Path $tmp) { Remove-Item $tmp -Force }
}
