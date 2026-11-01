# Build the 342x342 secondary display Wayland client.
$ErrorActionPreference = 'Stop'
$ROOT = Split-Path -Parent $PSScriptRoot
$ZIG = if ($env:ZIG) { $env:ZIG } else { "$ROOT\tools\zig-windows-x86_64-0.13.0\zig.exe" }
New-Item -ItemType Directory -Force "$ROOT\dist" | Out-Null
& $ZIG cc -target aarch64-linux-gnu.2.35 -O2 -Wall -Wextra -DXDG_SHELL_STANDARD `
    -I "$ROOT\sysroot\wl\usr\include" -I "$ROOT\sysroot\freetype\usr\include\freetype2" `
    -I "$ROOT\tools" -I "$ROOT\src\secondary_display" `
    "$ROOT\src\secondary_display\main.c" "$ROOT\src\secondary_display\state.c" `
    "$ROOT\src\secondary_display\config.c" "$ROOT\tools\xdg_shell_min.c" `
    "$ROOT\sysroot\lib\libwayland-client.so.0.20.0" "$ROOT\sysroot\lib\libfreetype.so.6.18.1" `
    '-Wl,--allow-shlib-undefined' -o "$ROOT\dist\secondary-ui"
if ($LASTEXITCODE -ne 0) { throw "secondary display build failed ($LASTEXITCODE)" }
Write-Host 'Built dist\secondary-ui'
