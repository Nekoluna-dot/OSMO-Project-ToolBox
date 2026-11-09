#!/bin/sh
# kiosk-exit.sh - leave kiosk exclusive mode: restore stock weston + DJI services.
# Launched in the background when desktop-ui exits (unit uses KillMode=process).
export XDG_RUNTIME_DIR=/run/user/root
# Stop the optional mirror before restoring the stock compositor.
/bin/systemctl stop storycam-display.service >/dev/null 2>&1 || true

# 仅实验性 Rust 桌面会启动 QS；未安装时忽略。
if [ -f /tmp/storycam-rust-qs ]; then
    /bin/systemctl stop qs.service >/dev/null 2>&1 || true
    rm -f /tmp/storycam-rust-qs
fi
FRONT_BL=/sys/class/backlight/panel1-backlight/brightness
if [ -f "$FRONT_BL" ] && [ -f /tmp/front-bl-prev ]; then
    PREV=$(cat /tmp/front-bl-prev 2>/dev/null)
    [ -n "$PREV" ] && echo "$PREV" > "$FRONT_BL" 2>/dev/null
    rm -f /tmp/front-bl-prev
fi

# 长续航模式可能还开着：交还相机前先把它还原，否则留在 powersave / 低亮度
[ -f /mnt/media_rw/emulated/StoryCam/power-mode.sh ] && \
    sh /mnt/media_rw/emulated/StoryCam/power-mode.sh off-quiet 2>/dev/null

pkill -f '[b]rowser-session.sh' 2>/dev/null
pkill -f '[o]sk-session.sh' 2>/dev/null
pkill -x osk 2>/dev/null
pkill -x chrome 2>/dev/null
pkill -f '[k]iosk-bridge.py' 2>/dev/null
pkill -f '[w]ayland-seat-proxy' 2>/dev/null
rm -f /tmp/browser-exit

# remove the weston patch drop-in so systemd restarts stock weston
rm -f /run/systemd/system/init_display.service.d/wfix.conf
rmdir /run/systemd/system/init_display.service.d 2>/dev/null
/bin/systemctl daemon-reload 2>/dev/null

# unmask DJI services
/bin/systemctl --runtime unmask \
  gui.service sub_gui.service dji_camera3.service 2>/dev/null
/bin/systemctl daemon-reload 2>/dev/null

/bin/systemctl restart init_display.service >/tmp/weston-stock.log 2>&1

i=0
while [ $i -lt 20 ]; do
  if [ -S /run/user/root/wayland-1 ] && pidof weston >/dev/null 2>&1; then
    break
  fi
  i=$((i + 1)); sleep 1
done

i=0
while [ $i -lt 3 ]; do
  /bin/systemctl start \
    gui.service sub_gui.service dji_camera3.service >/dev/null 2>&1
  /bin/systemctl is-active --quiet gui.service && break
  i=$((i + 1)); sleep 2
done

echo "kiosk-exit: weston=$(pidof weston) gui=$(/bin/systemctl is-active gui.service)"
