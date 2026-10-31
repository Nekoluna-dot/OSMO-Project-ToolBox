#!/bin/sh
# desktop-ui launcher (kiosk exclusive): patch weston / stop DJI, then run the
# LVGL desktop UI. On exit (signal) the UI restores stock weston + DJI via
# kiosk-exit.sh.
ulimit -c 0
/mnt/media_rw/emulated/StoryCam/kiosk-enter.sh >> /mnt/media_rw/emulated/StoryCam/desktop-ui.log 2>&1

exec env XDG_RUNTIME_DIR=/run/user/root \
         WAYLAND_DISPLAY=wayland-1 \
         HOME=/tmp \
    /mnt/media_rw/emulated/StoryCam/lvgl-ui >> /mnt/media_rw/emulated/StoryCam/desktop-ui.log 2>&1
