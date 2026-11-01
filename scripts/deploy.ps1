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
    [string]$Serial = "123456789ABCDEF",
    [switch]$InstallRust,
    [switch]$InstallQs,
    [switch]$InstallBrowser,
    [string]$ChromeDir = ""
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

function Ab {
    if ($args[0] -eq 'shell') {
        # Camera adbd may return a bogus shell-v2 status 255; use legacy shell
        # and an explicit remote exit marker instead of ignoring failures.
        $command = '(' + $args[1] + '); rc=$?; echo __STORYCAM_RC__$rc'
        $out = @(& $ADB -s $Serial shell -x $command)
        if ($LASTEXITCODE -ne 0 -or $out.Count -eq 0 -or $out[-1] -ne '__STORYCAM_RC__0') { throw "adb shell failed: $($args[1]) $out" }
        if ($out.Count -gt 1) { $out[0..($out.Count - 2)] }
    } else {
        & $ADB -s $Serial @args
        if ($LASTEXITCODE -ne 0) { throw "adb failed ($LASTEXITCODE): $args" }
    }
}

Write-Host "== 部署到 Action 5 Pro =="
Write-Host "   adb:    $ADB"
Write-Host "   serial: $Serial"
$devs = & $ADB devices 2>&1 | Select-String "$Serial\s+device"
if (-not $devs) { throw "设备 $Serial 未连接（adb devices 检查一下）" }
if ((Ab shell 'id -u') -ne '0') { throw 'root ADB required' }
if ((Ab shell 'systemctl is-active desktop-ui || true') -eq 'active') { throw 'Stop desktop-ui and back up existing files before deployment.' }
foreach ($f in @('lvgl-ui','rec-cam','secondary-ui')) {
    if (-not (Test-Path "$ROOT\dist\$f")) { throw "Missing dist\${f}: build before deployment" }
}
if ($InstallRust -and -not (Test-Path "$ROOT\dist\storycam-ui")) { throw 'Run scripts\build-rust.ps1 first' }
if ($InstallQs -and -not (Test-Path "$ROOT\dist\qs-daemon")) { throw 'Run scripts\build-qs.ps1 first' }
if ($InstallRust -or $InstallQs -or $InstallBrowser) {
    $python = Get-Command python -ErrorAction SilentlyContinue
    if (-not $python) { throw 'Python 3 is required for optional components' }
}
if ($InstallBrowser) {
    if (-not $ChromeDir) { $ChromeDir = Join-Path (Split-Path -Parent $ROOT) 'Action-Desktop\payload\chrome' }
    if (-not (Test-Path (Join-Path $ChromeDir 'chrome'))) {
        $remoteChrome = Ab shell "test -x $SC/chrome/chrome && echo yes || true"
        if ($remoteChrome -ne 'yes') { throw 'Chrome missing: provide -ChromeDir with an ARM64 Chrome distribution' }
    }
}
Ab shell "mkdir -p $SC/bin $SC/fonts"

# ---- 1) 二进制 ----
Write-Host "-- 二进制"
Ab push "$ROOT\dist\lvgl-ui"  "$SC/lvgl-ui"
Ab push "$ROOT\dist\rec-cam"  "$SC/rec-cam"
Ab push "$ROOT\dist\secondary-ui" "$SC/secondary-ui"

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
Ab push "$ROOT\deploy\secondary-ui.service" "/etc/systemd/system/secondary-ui.service"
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
$binList = @("$SC/lvgl-ui","$SC/rec-cam","$SC/secondary-ui","$SC/bin/desktop-ui-run.sh","$SC/bin/reccam-run.sh",
             "$SC/kiosk-enter.sh","$SC/kiosk-exit.sh","$SC/logs.sh","$SC/startweston.sh",
             "$SC/wifi-scan.sh","$SC/wifi-connect.sh","$SC/wifi-status.sh","$SC/wifi-off.sh",
             "$SC/sysinfo.sh","$SC/tasks.sh","$SC/volume.sh","$SC/ai-chat.sh",
             "$SC/rdp-start.sh","$SC/media-player.sh",
             "$SC/screen.sh","$SC/power-mode.sh","$SC/clip.sh","$SC/hotspot.sh",
             "$SC/rec-start.sh","$SC/rec-stop.sh","$SC/rec-shot.sh","$SC/rec-preview.sh",
             "$SC/wifitx.sh",
             "/data/reccam-start.sh","/data/storycam-desktop.sh","/data/sdexec.sh") -join " "

Ab shell "mount -o remount,exec $SC 2>/dev/null; sed -i 's/\r$//' $shList 2>/dev/null; chmod 755 $binList 2>/dev/null; chmod 644 /etc/systemd/system/desktop-ui.service /etc/systemd/system/secondary-ui.service /etc/systemd/system/reccam.service /etc/systemd/system/sdexec.service 2>/dev/null; systemctl daemon-reload; echo DONE"

# ---- 可选：Rust/QS/浏览器，不改变桌面选择或自动启动 ----
if ($InstallRust -or $InstallQs -or $InstallBrowser) {
    $optional = @("$ROOT\scripts\install-experimental.py", '--adb', $ADB, '--serial', $Serial)
    if ($InstallRust) { $optional += '--rust' }
    if ($InstallQs) { $optional += '--qs' }
    if ($InstallBrowser) { $optional += @('--browser', '--chrome', $ChromeDir) }
    & $python.Source @optional
    if ($LASTEXITCODE -ne 0) { throw "Optional installation failed ($LASTEXITCODE)" }
}

# ---- 7) 校验 ----
Write-Host "== 校验 =="
Ab shell "ls -la $SC/lvgl-ui $SC/rec-cam $SC/bin/reccam-run.sh /data/reccam-start.sh /etc/systemd/system/reccam.service 2>/dev/null | tail -6"

Write-Host ""
Write-Host "启动桌面:  adb -s $Serial shell 'systemctl start desktop-ui'"
Write-Host "启动录像UI: adb -s $Serial shell 'systemctl start reccam.service'"
Write-Host "回桌面:    adb -s $Serial shell 'systemctl stop reccam.service; systemctl start desktop-ui'"
Write-Host "WiFi传输:  adb -s $Serial shell 'sh $SC/wifitx.sh start'"