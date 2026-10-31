#!/bin/sh
# bootstrap (lives on /data, which is executable): make the SD executable again
# (vold remounts it noexec), then run the real launcher that lives on the SD.
mount -o remount,exec /mnt/media_rw/emulated 2>/dev/null
exec /mnt/media_rw/emulated/StoryCam/bin/desktop-ui-run.sh
