#!/bin/sh
# browser-session.sh [mode] - browser session with the standalone on-screen
# keyboard (native OSK), launched by the desktop.
#
# The input layer is osk-session.sh: `osk` is a real Wayland client that grabs
# the touchscreen, types through the seat proxy's synthetic wl_keyboard, and
# forwards every touch outside its keyboard to the app as wl_touch.
#
# Chrome normally runs *windowed*: its own toolbar/omnibox/menus are the browser
# UI and the address bar (the seat proxy routes touch into Chrome's popups too).
#
# Runs until Chrome exits (its own ✕ button, or /tmp/browser-exit) and then
# cleans up, so the desktop can take the touch device back.
#
# The desktop (action-desktop src/lvgl_ui/ui/ui_home.c) offers four entries:
#   "内置键盘 · 全屏/半屏" -> this script        "外置键盘 · 全屏/半屏" -> storycam-osk.sh
# with one argument, "full" or "half" (never a URL).  The JS in-page overlay is
# gone, so this path now runs the same native OSK session; the argument is
# forwarded so full/half still selects kiosk vs windowed Chrome.
#
# NOTE: "full" adds --kiosk, which hides Chrome's toolbar — and that toolbar is
# the address bar now, so pick "半屏" (half) for normal browsing.
MODE="$1"
rm -f /tmp/browser-exit

OSK=/mnt/media_rw/emulated/StoryCam/osk-session.sh
if [ "$BROWSER_KIOSK" = "1" ]; then
  "$OSK" full &
else
  "$OSK" "$MODE" &
fi
PID=$!

while kill -0 "$PID" 2>/dev/null; do
  [ -e /tmp/browser-exit ] && break
  sleep 1
done

rm -f /tmp/browser-exit
pkill -x chrome 2>/dev/null
pkill -x osk 2>/dev/null
pkill -f '[w]ayland-seat-proxy' 2>/dev/null
sleep 1
exit 0
