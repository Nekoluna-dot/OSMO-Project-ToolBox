#!/bin/sh
# reccam-run.sh — 真正的启动器（与 desktop-ui-run.sh 同构）
ulimit -c 0
SC=/mnt/media_rw/emulated/StoryCam

# 进入 kiosk exclusive 模式（重启打过补丁的 weston，踢掉 DJI GUI）
$SC/kiosk-enter.sh >> $SC/reccam.log 2>&1

# 两块屏都点亮
echo 200 > /sys/class/backlight/panel0-backlight/brightness 2>/dev/null
echo 200 > /sys/class/backlight/panel1-backlight/brightness 2>/dev/null

# 起取景帧生产者（它自己会在空闲/录像间调度，并负责关 qmmf-server）
export HOME=/tmp
export XDG_RUNTIME_DIR=/run/user/root
export WAYLAND_DISPLAY=wayland-1
setsid sh $SC/rec-preview.sh >> $SC/reccam.log 2>&1 </dev/null &
sleep 1

# 前台跑 UI（systemd 跟踪它）
exec env XDG_RUNTIME_DIR=/run/user/root \
         WAYLAND_DISPLAY=wayland-1 \
         HOME=/tmp \
    $SC/rec-cam >> $SC/reccam.log 2>&1