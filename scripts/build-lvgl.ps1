# build-lvgl.ps1 — compile LVGL + the lvgl_ui app for aarch64-linux (zig).
$ErrorActionPreference = "Stop"
$ROOT = Split-Path -Parent $PSScriptRoot
$ZIG = if ($env:ZIG) { $env:ZIG } else { "$ROOT\tools\zig-windows-x86_64-0.13.0\zig.exe" }

# zig defaults to %LOCALAPPDATA%\zig, which is not always writable; keep the
# caches inside the checkout unless the caller already picked a location.
if (-not $env:ZIG_GLOBAL_CACHE_DIR) { $env:ZIG_GLOBAL_CACHE_DIR = "$ROOT\.zig-cache\global" }
if (-not $env:ZIG_LOCAL_CACHE_DIR)  { $env:ZIG_LOCAL_CACHE_DIR  = "$ROOT\.zig-cache\local" }
# zig also stages temp files in %TEMP%; some environments deny that to child
# processes, so build against a checkout-local temp dir.
$env:TEMP = "$ROOT\.tmp"
$env:TMP  = "$ROOT\.tmp"
New-Item -ItemType Directory -Force -Path $env:ZIG_GLOBAL_CACHE_DIR, $env:ZIG_LOCAL_CACHE_DIR, $env:TEMP | Out-Null

$srcs = @()
$srcs += (Get-ChildItem "$ROOT\vendor\lvgl\src" -Recurse -Filter *.c | ForEach-Object { $_.FullName })
$srcs += (Get-ChildItem "$ROOT\src\lvgl_ui" -Recurse -Filter *.c | ForEach-Object { $_.FullName })
$srcs += "$ROOT\src\secondary_display\config.c"
$srcs += "$ROOT\tools\xdg_shell_min.c"
$srcs += "$ROOT\sysroot\lib\libwayland-client.so.0.20.0"
$srcs += "$ROOT\sysroot\lib\libfreetype.so.6.18.1"

New-Item -ItemType Directory -Force -Path "$ROOT\dist" | Out-Null
Write-Host ("files: " + $srcs.Count)

$a = @(
  'cc','-target','aarch64-linux-gnu.2.35','-O2','-g',
  '-I', "$ROOT\vendor\lvgl",
  '-I', "$ROOT\src\lvgl_ui",
  '-I', "$ROOT\src\lvgl_ui\ui",
  '-I', "$ROOT\src\lvgl_ui\logic",
  '-I', "$ROOT\sysroot\wl\usr\include",
  '-I', "$ROOT\sysroot\freetype\usr\include\freetype2",
  '-I', "$ROOT\tools",
  '-DLV_CONF_INCLUDE_SIMPLE', '-DXDG_SHELL_STANDARD'
) + $srcs + @(
  '-Wl,--allow-shlib-undefined',
  '-o', "$ROOT\dist\lvgl-ui"
)

& $ZIG @a
Write-Host "BUILD_RC=$LASTEXITCODE"
exit $LASTEXITCODE
