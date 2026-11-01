#!/bin/sh
# bootstrap (lives on /data, executable): remount the SD exec, then run the
# browser session that lives on the SD (native OSK; the old in-page overlay was
# removed on 2026-10-05).  Called by the desktop card with one argument:
# "full" (kiosk, no toolbar) or "half" (windowed, native address bar).
mount -o remount,exec /mnt/media_rw/emulated 2>/dev/null
exec /mnt/media_rw/emulated/StoryCam/browser-session.sh "$@"
