#!/bin/sh
# kiosk-enter.sh - enter kiosk exclusive mode:
#   1) runtime-mask + stop DJI GUI services (they use private set_position and
#      would be kicked by our patched weston);
#   2) add a systemd runtime drop-in to preload libwfix into weston, then let
#      systemd restart it (weston stays in init_display's cgroup);
#   3) install CJK fonts.
export XDG_RUNTIME_DIR=/run/user/root

# ★ 亮度必须走 DSI 的调试口直通（backlight sysfs 被 aod_status 拦掉），
#   所以 debugfs 一定要在：没挂就挂上，否则调亮度会静默失效。
mount -t debugfs none /sys/kernel/debug 2>/dev/null

# clear any leftover browser session (its supervisor would keep relaunching Chrome)
pkill -f '[b]rowser-session.sh' 2>/dev/null
pkill -f '[o]sk-session.sh' 2>/dev/null
# ★ 这三样会**独占触摸设备**（EVIOCGRAB）：只要残留一个，桌面就再也收不到触摸，
#   表现就是"点什么都没反应"（连亮度滑杆都拖不动）。启动前必须清干净。
pkill -x osk 2>/dev/null
pkill -f '[w]ayland-seat-proxy' 2>/dev/null
pkill -x chrome 2>/dev/null
sleep 1
pkill -x osk 2>/dev/null
pkill -x chrome 2>/dev/null
pkill -f '[k]iosk-bridge.py' 2>/dev/null
pkill -f '[w]ayland-seat-proxy' 2>/dev/null
rm -f /tmp/browser-exit

/bin/systemctl --runtime mask --now \
  gui.service sub_gui.service dji_camera3.service 2>/dev/null
/bin/systemctl daemon-reload 2>/dev/null

mkdir -p /run/systemd/system/init_display.service.d
printf '[Service]\nEnvironment=LD_PRELOAD=/mnt/media_rw/emulated/StoryCam/libwfix.so\n' \
  > /run/systemd/system/init_display.service.d/wfix.conf
/bin/systemctl daemon-reload 2>/dev/null
/bin/systemctl restart init_display.service >/tmp/weston-patched.log 2>&1

i=0
while [ $i -lt 20 ]; do
  if [ -S /run/user/root/wayland-1 ] && pidof weston >/dev/null 2>&1; then
    break
  fi
  i=$((i + 1)); sleep 1
done

mkdir -p /tmp/.fonts
cp /mnt/media_rw/emulated/StoryCam/fonts/*.ttf /tmp/.fonts/ 2>/dev/null
HOME=/tmp fc-cache -f >/dev/null 2>&1

echo "kiosk-enter: weston=$(pidof weston)"
