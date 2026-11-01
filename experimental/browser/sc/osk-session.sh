#!/bin/sh
# osk-session.sh [mode] [url] - run a wayland app (windowed Chrome) with the
# standalone on-screen keyboard:
#   proxy(WLSEAT_TOUCH_FIFO) <- osk forwards outside-keyboard touches + keys
#   app (WAYLAND_DISPLAY=wayland-9) gets a synthetic seat (touch+keyboard)
#   osk (WAYLAND_DISPLAY=wayland-1) grabs /dev/input, draws the bottom keyboard
# mode "full" adds --kiosk (hides Chrome's own toolbar/omnibox; the native UI is
# the address bar otherwise, so this is only useful for kiosk-style pages).
export XDG_RUNTIME_DIR=/run/user/root
APP_DISPLAY=wayland-9
MODE="$1"
URL="${2:-about:blank}"
OSK_KIOSK=""
[ "$MODE" = "full" ] && OSK_KIOSK="--kiosk"

# turn the small front screen off while the browser runs (Chrome would
# otherwise maximize across both weston outputs and leak its UI onto it)
FRONT_BL=/sys/class/backlight/panel1-backlight/brightness
FRONT_PREV=""
if [ -f "$FRONT_BL" ]; then
  FRONT_PREV=$(cat "$FRONT_BL" 2>/dev/null)
  echo 0 > "$FRONT_BL" 2>/dev/null
fi

ulimit -c 0 2>/dev/null
rm -f /blackbox/system/coredump/core.chrome.* 2>/dev/null
rm -f /tmp/browser-exit

# ensure weston is patched (standard xdg) so the app can connect
if ! tr '\0' '\n' < /proc/$(pidof weston)/environ 2>/dev/null | grep -q 'LD_PRELOAD=.*libwfix'; then
  /mnt/media_rw/emulated/StoryCam/kiosk-enter.sh >/tmp/osk-enter.log 2>&1
fi

# 1) seat proxy, touch fed from the keyboard process via FIFO
chmod 755 /mnt/media_rw/emulated/StoryCam/wayland-seat-proxy /mnt/media_rw/emulated/StoryCam/osk 2>/dev/null
pkill -f '[w]ayland-seat-proxy' 2>/dev/null
rm -f /tmp/wltouch.fifo /tmp/wlkey.fifo /tmp/wlpopup.fifo
sleep 0.3
WLSEAT_TOUCH_FIFO=/tmp/wltouch.fifo \
  setsid /mnt/media_rw/emulated/StoryCam/wayland-seat-proxy /run/user/root/wayland-9 /run/user/root/wayland-1 \
  >/tmp/wlproxy.out 2>&1 </dev/null &
sleep 1

# 2) the app (kiosk Chrome here)
pkill -x chrome 2>/dev/null
pkill -x osk 2>/dev/null
sleep 1
# persistent profile on /data (ext4: supports the lock/symlink files Chrome
# needs; exfat on the SD card does not). Keeps history/cookies/logins across
# sessions and reboots (fall back to /tmp when /data can't be written).
PROFILE=/data/chrome-prof
mkdir -p "$PROFILE/Default" 2>/dev/null || PROFILE=/tmp/chrome-prof
# A crashed previous run makes Chrome offer "Restore pages?" and the bubble
# cannot be dismissed with touch.  Clear the crash marker, restore the session
# automatically and hide the bubble as well (belt and braces).
if [ -f "$PROFILE/Default/Preferences" ]; then
  sed -i 's/"exit_type":"Crashed"/"exit_type":"Normal"/g; s/"exited_cleanly":false/"exited_cleanly":true/g' \
      "$PROFILE/Default/Preferences" 2>/dev/null
fi
export HOME=/tmp
export LD_LIBRARY_PATH=/mnt/media_rw/emulated/StoryCam/chrome-libs:/mnt/media_rw/emulated/StoryCam/chrome-libs-full
# PulseAudio runs as a system daemon here; its socket is the legacy
# /var/run/pulse/native, not the XDG per-user path. Point Chrome (and the
# volume helper below) at the real socket so audio is not "connection refused".
PULSE_SOCK=""
for S in /var/run/pulse/native /run/user/root/pulse/native; do
  [ -S "$S" ] && { PULSE_SOCK="unix:$S"; break; }
done
if [ -n "$PULSE_SOCK" ]; then export PULSE_SERVER="$PULSE_SOCK"; fi
# apply the desktop's saved volume before Chrome can grab the sink
SAVED=$(sed -n 's/^volume=\([0-9][0-9]*\)$/\1/p' /mnt/media_rw/emulated/StoryCam/desktop-settings.cfg 2>/dev/null)
if [ -n "$SAVED" ]; then
  sh /mnt/media_rw/emulated/StoryCam/volume.sh set "$SAVED" >/dev/null 2>&1
fi
WAYLAND_DISPLAY=$APP_DISPLAY nohup /mnt/media_rw/emulated/StoryCam/chrome/chrome \
  $OSK_KIOSK --ozone-platform=wayland --no-sandbox --no-first-run --disable-dev-shm-usage \
  --disable-gpu --in-process-gpu --disable-gpu-sandbox \
  --touch-events=enabled --no-default-browser-check --disable-infobars \
  --force-dark-mode --enable-features=WebContentsForceDark \
  --test-type --restore-last-session --hide-crash-restore-bubble \
  --user-data-dir=$PROFILE --remote-debugging-port=9333 \
  --remote-allow-origins=* --window-size=712,400 "$URL" > /tmp/chrome-head.log 2>&1 &

# wait until the app's first frame is actually mapped, so the keyboard stacks
# on top of it (software Chrome can take a while to map its surface)
i=0
while [ $i -lt 60 ]; do
  grep -q 'surface mapped' /tmp/wlproxy.log && break
  i=$((i + 1)); sleep 1
done
sleep 3

# 3) the standalone keyboard (talks to weston directly; grabs /dev/input)
HOME=/tmp WAYLAND_DISPLAY=wayland-1 \
  setsid /mnt/media_rw/emulated/StoryCam/osk >/tmp/osk.log 2>&1 </dev/null &
sleep 1

echo "chrome=$(pgrep -x chrome | wc -l) osk=$(pgrep -x osk | wc -l) proxy=$(pgrep -f '[w]ayland-seat-proxy' | wc -l)"

# 4) supervise until Chrome exits (its own ✕) or the OSK asks us to stop
#    (the keyboard's 退出 button raises /tmp/browser-exit), then clean up so the
#    desktop can resume.
while pgrep -x chrome >/dev/null 2>&1; do
  [ -e /tmp/browser-exit ] && break
  sleep 1
done
rm -f /tmp/browser-exit
pkill -x chrome 2>/dev/null
pkill -x osk 2>/dev/null
pkill -f '[w]ayland-seat-proxy' 2>/dev/null
sleep 0.3
# hand the small front screen back (the desktop/DJI takes over its backlight)
if [ -f "$FRONT_BL" ] && [ -n "$FRONT_PREV" ]; then
  echo "$FRONT_PREV" > "$FRONT_BL" 2>/dev/null
fi
exit 0
