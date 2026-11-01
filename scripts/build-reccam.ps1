# build-reccam.ps1 — 编译独立的记录相机 app（rec-cam），复用桌面 app 的平台层。
$ErrorActionPreference = "Stop"
$ROOT = Split-Path -Parent $PSScriptRoot
$ZIG = if ($env:ZIG) { $env:ZIG } else { "$ROOT\tools\zig-windows-x86_64-0.13.0\zig.exe" }

if (-not $env:ZIG_GLOBAL_CACHE_DIR) { $env:ZIG_GLOBAL_CACHE_DIR = "$ROOT\.zig-cache\global" }
if (-not $env:ZIG_LOCAL_CACHE_DIR)  { $env:ZIG_LOCAL_CACHE_DIR  = "$ROOT\.zig-cache\local" }
$env:TEMP = "$ROOT\.tmp"
$env:TMP  = "$ROOT\.tmp"
New-Item -ItemType Directory -Force -Path $env:ZIG_GLOBAL_CACHE_DIR, $env:ZIG_LOCAL_CACHE_DIR, $env:TEMP, "$ROOT\dist" | Out-Null

$srcs = @()
# LVGL 本体
$srcs += (Get-ChildItem "$ROOT\vendor\lvgl\src" -Recurse -Filter *.c | ForEach-Object { $_.FullName })
# 复用平台层 + 字体
$srcs += "$ROOT\src\lvgl_ui\lvgl_port.c"
$srcs += "$ROOT\src\lvgl_ui\touch_state.c"
$srcs += "$ROOT\src\lvgl_ui\thermal.c"
$srcs += "$ROOT\src\lvgl_ui\ui\ui_font.c"
# 本 app 自己的源
$srcs += (Get-ChildItem "$ROOT\reccam" -Recurse -Filter *.c | ForEach-Object { $_.FullName })
# Wayland / FreeType 预编译库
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
  '-I', "$ROOT\sysroot\wl\usr\include",
  '-I', "$ROOT\sysroot\freetype\usr\include\freetype2",
  '-I', "$ROOT\tools",
  '-DLV_CONF_INCLUDE_SIMPLE', '-DXDG_SHELL_STANDARD'
) + $srcs + @(
  '-Wl,--allow-shlib-undefined',
  '-o', "$ROOT\dist\rec-cam"
)

& $ZIG @a
Write-Host "BUILD_RC=$LASTEXITCODE"
exit $LASTEXITCODE
