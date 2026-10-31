# deploy.ps1 - 一键部署：桌面(lvgl-ui) + 独立录像UI(rec-cam) + 全部设备脚本
#
# 用法:
#   powershell -ExecutionPolicy Bypass -File scripts\deploy.ps1
#   powershell -ExecutionPolicy Bypass -File scripts\deploy.ps1 -Serial 123456789ABCDEF
#
# 注意: 本机同时连着 Action 5 Pro(相机) 和 DJI RC Pro(遥控器)，
#       必须用 -s 指定相机序列号，否则 adb 会报 "more than one device"。
param(
    [string]$Adb    = "",
    [string]$Serial = "123456789ABCDEF"
)
$ErrorActionPreference = "Stop"
$ROOT = Split-Path -Parent $PSScriptRoot
$SC   = "/mnt/media_rw/emulated/StoryCam"

# ---- adb 定位：-Adb / $env:ADB / D:\工具 / 桌面 / PATH ----
$ADB = $Adb
if (-not $ADB) { $ADB = $env:ADB }
foreach ($c in @("D:\工具\platform-tools\adb.exe",
                 "C:\Users\Administrator\Desktop\platform-tools\adb.exe")) {
    if (-not $ADB -and (Test-Path $c)) { $ADB = $c }
}
if (-not $ADB) {
    $cmd = Get-Command adb -ErrorAction SilentlyContinue
    if ($cmd) { $ADB = $cmd.Source }
}
if (-not $ADB -or -not (Test-Path $ADB)) {
    throw "adb.exe 未找到 —— 用 -Adb <路径> 或设置环境变量 ADB"
}

function Ab { & $ADB -s $Serial @args }

Write-Host "== 部署到 Action 5 Pro =="
Write-Host "   adb:    $ADB"
Write-Host "   serial: $Serial"
$devs = & $ADB devices 2>&1 | Select-String "$Serial\s+device"
if (-not $devs) { throw "设备 $Serial 未连接（adb devices 检查一下）" }

# ---- 1) 二进制 ----
Write-Host "-- 二进制"
Ab push "$ROOT\dist\lvgl-ui"  "$SC/lvgl-ui"
Ab push "$ROOT\dist\rec-cam"  "$SC/rec-cam"

# ---- 2) 桌面启动器 + kiosk 基础设施 ----
Write-Host "-- 启动器 / kiosk"
Ab push "$ROOT\deploy\desktop-ui-run.sh" "$SC/bin/desktop-ui-run.sh"
Ab push "$ROOT\device\kiosk-enter.sh"    "$SC/kiosk-enter.sh"
Ab push "$ROOT\device\kiosk-exit.sh"     "$SC/kiosk-exit.sh"
Ab push "$ROOT\device\logs.sh"           "$SC/logs.sh"
Ab push "$ROOT\device\startweston.sh"    "$SC/startweston.sh"
Ab push "$ROOT\deploy\libwfix.so"        "$SC/libwfix.so"
if (Test-Path "$ROOT\assets\fonts") {
    Ab push "$ROOT\assets\fonts\." "$SC/fonts/"
} else {
    Write-Host "   (跳过字体: 本地无 assets\fonts，沿用设备上的)"
}

# ---- 3) 桌面功能后端 ----
Write-Host "-- 桌面后端 (wifi / sysinfo / ai / rdp / media)"
foreach ($f in @("wifi-scan.sh","wifi-connect.sh","wifi-status.sh","wifi-off.sh",
                 "sysinfo.sh","tasks.sh","volume.sh","ai-chat.sh","ai-chat.py",
                 "rdp-start.sh","media-player.sh",
                 "screen.sh","power-mode.sh","clip.sh","hotspot.sh")) {
    Ab push "$ROOT\device\$f" "$SC/$f"
}

# ---- 4) 录像 UI（独立）----
Write-Host "-- 录像后端 (rec-*)"
foreach ($f in @("rec-start.sh","rec-stop.sh","rec-shot.sh","rec-preview.sh","wifitx.sh")) {
    Ab push "$ROOT\device\$f" "$SC/$f"
}
Ab push "$ROOT\device\reccam-run.sh"   "$SC/bin/reccam-run.sh"
Ab push "$ROOT\device\reccam-start.sh" "/data/reccam-start.sh"
Ab push "$ROOT\device\reccam.service"  "/etc/systemd/system/reccam.service"

# ---- 5) 系统单元 ----
Write-Host "-- systemd"
Ab push "$ROOT\deploy\storycam-desktop.sh" "/data/storycam-desktop.sh"
Ab push "$ROOT\deploy\desktop-ui.service"  "/etc/systemd/system/desktop-ui.service"
Ab push "$ROOT\deploy\sdexec.service"      "/etc/systemd/system/sdexec.service"
Ab push "$ROOT\deploy\sdexec.sh"           "/data/sdexec.sh"

# ---- 6) CRLF + 权限（SD 默认 noexec，装载时必须 remount exec）----
Write-Host "-- 修 CRLF / 权限"
$shList = @("$SC/bin/desktop-ui-run.sh","$SC/bin/reccam-run.sh","$SC/kiosk-enter.sh",
            "$SC/kiosk-exit.sh","$SC/logs.sh","$SC/startweston.sh",
            "$SC/wifi-scan.sh","$SC/wifi-connect.sh","$SC/wifi-status.sh","$SC/wifi-off.sh",
            "$SC/sysinfo.sh","$SC/tasks.sh","$SC/volume.sh","$SC/ai-chat.sh",
            "$SC/rdp-start.sh","$SC/media-player.sh",
            "$SC/screen.sh","$SC/power-mode.sh","$SC/clip.sh","$SC/hotspot.sh",
            "$SC/rec-start.sh","$SC/rec-stop.sh","$SC/rec-shot.sh","$SC/rec-preview.sh",
            "$SC/wifitx.sh",
            "/data/reccam-start.sh","/data/storycam-desktop.sh","/data/sdexec.sh") -join " "
$binList = @("$SC/lvgl-ui","$SC/rec-cam","$SC/bin/desktop-ui-run.sh","$SC/bin/reccam-run.sh",
             "$SC/kiosk-enter.sh","$SC/kiosk-exit.sh","$SC/logs.sh","$SC/startweston.sh",
             "$SC/wifi-scan.sh","$SC/wifi-connect.sh","$SC/wifi-status.sh","$SC/wifi-off.sh",
             "$SC/sysinfo.sh","$SC/tasks.sh","$SC/volume.sh","$SC/ai-chat.sh",
             "$SC/rdp-start.sh","$SC/media-player.sh",
             "$SC/screen.sh","$SC/power-mode.sh","$SC/clip.sh","$SC/hotspot.sh",
             "$SC/rec-start.sh","$SC/rec-stop.sh","$SC/rec-shot.sh","$SC/rec-preview.sh",
             "$SC/wifitx.sh",
             "/data/reccam-start.sh","/data/storycam-desktop.sh","/data/sdexec.sh") -join " "

Ab shell "mount -o remount,exec $SC 2>/dev/null; sed -i 's/\r$//' $shList 2>/dev/null; chmod 755 $binList 2>/dev/null; chmod 644 /etc/systemd/system/desktop-ui.service /etc/systemd/system/reccam.service /etc/systemd/system/sdexec.service 2>/dev/null; systemctl daemon-reload; echo DONE"

# ---- 7) 校验 ----
Write-Host "== 校验 =="
Ab shell "ls -la $SC/lvgl-ui $SC/rec-cam $SC/bin/reccam-run.sh /data/reccam-start.sh /etc/systemd/system/reccam.service 2>/dev/null | tail -6"

Write-Host ""
Write-Host "启动桌面:  adb -s $Serial shell 'systemctl start desktop-ui'"
Write-Host "启动录像UI: adb -s $Serial shell 'systemctl start reccam.service'"
Write-Host "回桌面:    adb -s $Serial shell 'systemctl stop reccam.service; systemctl start desktop-ui'"
Write-Host "WiFi传输:  adb -s $Serial shell 'sh $SC/wifitx.sh start'"