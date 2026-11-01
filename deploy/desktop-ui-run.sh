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
    FRONT_BL=/sys/class/backlight/panel1-backlight/brightness
    if [ -f "$FRONT_BL" ]; then
        cat "$FRONT_BL" > /tmp/front-bl-prev 2>/dev/null
        echo 0 > "$FRONT_BL" 2>/dev/null
    fi
fi
# QS is explicitly enabled at installation; it may be used with either UI.
if [ -f "$SC/qs-enabled" ] && [ -x "$SC/qs-daemon" ]; then
    touch /tmp/storycam-rust-qs
    /bin/systemctl start qs.service >/tmp/qs-service.log 2>&1 &
fi
exec env XDG_RUNTIME_DIR=/run/user/root \
         WAYLAND_DISPLAY=wayland-1 \
         HOME=/tmp \
    "$BIN" >> "$SC/desktop-ui.log" 2>&1
