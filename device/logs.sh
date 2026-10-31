#!/bin/sh
# logs.sh �?实时查看所有相关日志（Ctrl+C 退出）
tail -n 40 -f \
  /mnt/media_rw/emulated/StoryCam/desktop-ui.log \
  /tmp/kiosk-bridge.log \
  /tmp/chrome-head.log \
  /tmp/weston-patched.log \
  /tmp/weston-stock.log \
  /tmp/kiosk-exit.log 2>/dev/null
