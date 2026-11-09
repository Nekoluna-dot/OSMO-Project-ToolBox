#!/bin/sh
# Restore the stock camera if the custom desktop process dies unexpectedly.
# The player is a separate child and returns to the file manager; this guard is
# only for a desktop/Slint/LVGL crash or an unhandled compositor disconnect.
SC=/mnt/media_rw/emulated/StoryCam
target=${1:?desktop pid required}
lock=/tmp/storycam-kiosk-exit.lock
while kill -0 "$target" 2>/dev/null; do
    sleep 2
done
# A normal desktop stop and a crash both need the same stock restore. Serialize
# it because the systemd stop path may also invoke kiosk-exit.
if ! mkdir "$lock" 2>/dev/null; then
    exit 0
fi
trap 'rmdir "$lock" 2>/dev/null' EXIT INT TERM
printf '%s\n' "desktop-watchdog: pid $target exited" >> "$SC/desktop-ui.log"
"$SC/kiosk-exit.sh" >> "$SC/desktop-ui.log" 2>&1
