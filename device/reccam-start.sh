#!/bin/sh
# reccam-start.sh — /data 上的引导器（/data 可执行，SD 默认 noexec）
# 与 storycam-desktop.sh 完全同构：重挂载 SD 为 exec，然后跑真实启动器。
mount -o remount,exec /mnt/media_rw/emulated 2>/dev/null
exec /mnt/media_rw/emulated/StoryCam/bin/reccam-run.sh