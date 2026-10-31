# check-env.ps1 - 检查这台机器能不能编、能不能部署
$ErrorActionPreference = "Continue"
$ROOT = Split-Path -Parent $PSScriptRoot
$ok = $true

Write-Host "== 工具链 =="
$zig = "$ROOT\tools\zig-x86_64-windows-0.16.0\zig.exe"
if (Test-Path $zig) { Write-Host "  zig: OK ($(& $zig version))" } else { Write-Host "  zig: 缺失"; $ok = $false }

Write-Host "== 依赖 =="
foreach ($f in @("vendor\lvgl\lvgl.h", "sysroot\lib\libwayland-client.so.0.20.0", "sysroot\lib\libfreetype.so.6.18.1")) {
    if (Test-Path (Join-Path $ROOT $f)) { Write-Host "  $f OK" } else { Write-Host "  $f 缺失"; $ok = $false }
}

Write-Host "== adb / 设备 =="
$adb = $null
foreach ($c in @("D:\工具\platform-tools\adb.exe", "adb")) {
    try { & $c version > $null 2>&1; $adb = $c; break } catch { }
}
if (-not $adb) {
    Write-Host "  adb: 未找到"
    $ok = $false
} else {
    Write-Host "  adb: $adb"
    & $adb devices
}

if ($ok) { Write-Host ""; Write-Host "环境检查通过" } else { Write-Host ""; Write-Host "有缺失，见上"; exit 1 }