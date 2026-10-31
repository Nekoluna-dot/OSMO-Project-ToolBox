#!/bin/sh
# rec-stop.sh — 停止录制（发 INT 让 gst-launch 走 EOS，mp4 正常封口）
PID=/tmp/reccam.pid
ST=/tmp/reccam.status

if [ ! -f "$PID" ]; then
  echo "idle|没有在录" > $ST
  exit 0
fi
P=$(cat $PID 2>/dev/null)
if [ -n "$P" ] && kill -0 "$P" 2>/dev/null; then
  echo "stopping" > $ST
  # SIGINT 触发 EOS：muxer 才能写出正确的 moov
  pkill -INT -P "$P" 2>/dev/null
  kill -INT "$P" 2>/dev/null
  # 最多等 8 秒收尾
  i=0
  while [ $i -lt 16 ] && kill -0 "$P" 2>/dev/null; do
    sleep 0.5
    i=$((i+1))
  done
  kill -0 "$P" 2>/dev/null && kill -9 "$P" 2>/dev/null
else
  echo "idle|进程已结束" > $ST
fi
