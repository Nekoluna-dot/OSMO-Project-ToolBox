#!/bin/sh
# bootstrap (lives on /data, executable): remount the SD exec, then run osk-session.sh
mount -o remount,exec /mnt/media_rw/emulated 2>/dev/null
exec /mnt/media_rw/emulated/StoryCam/osk-session.sh "$@"
