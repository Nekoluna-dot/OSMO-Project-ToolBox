#!/bin/sh
# Wait for the SD card mount, then remount it executable.
# exfat mounts noexec by default; our runtime lives on it.
i=0
while [ $i -lt 60 ]; do
  grep -q ' /mnt/media_rw/emulated ' /proc/mounts && break
  i=$((i + 1))
  sleep 1
done
mount -o remount,exec /mnt/media_rw/emulated
echo "sdexec: $(grep emulated /proc/mounts)"
