#!/bin/sh
# rec-shot.sh — 从当前录像流里抓一帧 JPEG（不动录像本身）
OUTDIR=/mnt/media_rw/emulated/DCIM
ST=/tmp/reccam.status
PID=/tmp/reccam.pid
STAMP=$(date +%Y%m%d_%H%M%S)
OUT=$OUTDIR/SHOT_${STAMP}.jpg

if [ -f "$PID" ] && kill -0 "$(cat $PID 2>/dev/null)" 2>/dev/null; then
  # 录制中：用独立的短管线抓一帧（相机独占，只能等录制停了再抓）
  echo "shot|录制中无法抓拍" > $ST
  exit 0
fi

systemctl stop dji_camera3 2>/dev/null
systemctl stop dji_media 2>/dev/null
sleep 1.5
pgrep -x qmmf-server >/dev/null || ( /usr/bin/qmmf-server >/dev/null 2>&1 & )
sleep 1.5

timeout -s INT 8 gst-launch-1.0 -e -q \
  qtiqmmfsrc camera=0 sensor-mode=9 frc-mode=1 ! \
  "video/x-raw(memory:GBM),format=NV12,width=3840,height=2160,framerate=30/1" ! \
  djicamc2venc control-rate=disable quant-i-frames=2 quant-p-frames=2 ! \
  h265parse ! avdec_h265 ! videoconvert ! jpegenc ! \
  multifilesink location=$OUT max-files=1 >/dev/null 2>&1

systemctl start dji_camera3 2>/dev/null
systemctl start dji_media 2>/dev/null

if [ -s "$OUT" ]; then
  echo "shot|已抓拍 $(basename $OUT)" > $ST
else
  echo "shot|抓拍失败" > $ST
fi
