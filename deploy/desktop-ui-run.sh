#!/bin/sh
# desktop-ui launcher (kiosk exclusive): patch weston / stop DJI, then run the
# LVGL desktop UI. On exit (signal) the UI restores stock weston + DJI via
# kiosk-exit.sh.
ulimit -c 0
/mnt/media_rw/emulated/StoryCam/kiosk-enter.sh >> /mnt/media_rw/emulated/StoryCam/desktop-ui.log 2>&1

SC=/mnt/media_rw/emulated/StoryCam
BIN="$SC/lvgl-ui"
if [ "$(tr -d '\r\n ' < "$SC/ui-kernel.cfg" 2>/dev/null)" = slint ] && [ -x "$SC/storycam-ui" ]; then
    BIN="$SC/storycam-ui"
fi
# Optional companion surface; non-blocking avoids a systemd ordering cycle.
if [ -x "$SC/secondary-ui" ] && [ -f /etc/systemd/system/secondary-ui.service ]; then
    /bin/systemctl start --no-block secondary-ui.service >/tmp/secondary-service.log 2>&1 || true
fi
# Independent mirror service; never changes Weston configuration or small screen.
if [ -f "$SC/external-display-enabled" ] && [ -x "$SC/storycam-mirror" ] && [ -f /etc/systemd/system/storycam-display.service ]; then
    /bin/systemctl start --no-block storycam-display.service >/tmp/display-service.log 2>&1 || true
fi
# QS is explicitly enabled at installation; it may be used with either UI.
if [ -f "$SC/qs-enabled" ] && [ -x "$SC/qs-daemon" ]; then
    touch /tmp/storycam-rust-qs
    /bin/systemctl start qs.service >/tmp/qs-service.log 2>&1 &
fi
# Last-resort guard: if the desktop process crashes, restore stock camera.
if [ -x "$SC/desktop-watchdog.sh" ]; then
    "$SC/desktop-watchdog.sh" $$ >/dev/null 2>&1 &
fi
exec env XDG_RUNTIME_DIR=/run/user/root \
         WAYLAND_DISPLAY=wayland-1 \
         HOME=/tmp \
    "$BIN" >> "$SC/desktop-ui.log" 2>&1
