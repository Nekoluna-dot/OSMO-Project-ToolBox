#!/bin/sh
# rec-preview.sh — 常驻低负载取景管线（720p @ 5fps）
#
# 设计要点（这是踩过坑之后的结论）：
#   * 不能每抓一帧就起停 qmmf-server：CMA(616MB) 会反复碎片化，
#     导致 8K 录制拿不到 47.5MB/帧 的连续内存而崩溃。
#   * 所以这里维持"一条常驻管线"，只在它死掉时重启。
#   * 录像开始前由 rec-start.sh 统一停掉本进程（写 /tmp/reccam.pause）。
SC=/mnt/media_rw/emulated/StoryCam
PIDF=/tmp/reccam.pid
PAUSE=/tmp/reccam.pause
OUT=/tmp/reccam-preview.raw
TMP=/tmp/recpv
EXPECT=372240          # 470*264*3

[ -f /tmp/reccam-preview.pid ] && kill -0 "$(cat /tmp/reccam-preview.pid 2>/dev/null)" 2>/dev/null && exit 0
echo $$ > /tmp/reccam-preview.pid

cleanup() {
  # 只杀自己起的那个管线（$GPPID），绝不能 killall —— 会误杀录制管线
  [ -n "${GPPID:-}" ] && kill -9 $GPPID 2>/dev/null
  if [ ! -f "$PAUSE" ] && [ ! -f "$PIDF" ]; then
    systemctl stop qmmf-server 2>/dev/null
  fi
  rm -f /tmp/reccam-preview.pid
  rm -rf $TMP
}
trap cleanup EXIT INT TERM

mkdir -p $TMP
echo "[pv] start $(date +%H:%M:%S)" >> $SC/reccam.log

# 相机服务只拉一次
systemctl stop dji_camera3 2>/dev/null
systemctl stop dji_media  2>/dev/null
sleep 2
systemctl restart qmmf-server 2>/dev/null
sleep 3

FAIL=0
while true; do
  # 录像中 / 暂停 -> 交还相机
  if [ -f "$PAUSE" ] || { [ -f "$PIDF" ] && kill -0 "$(cat $PIDF 2>/dev/null)" 2>/dev/null; }; then
    [ -n "${GPPID:-}" ] && kill -9 $GPPID 2>/dev/null
    GPPID=""
    systemctl stop qmmf-server 2>/dev/null
    sleep 2
    # 录制结束后重新拉起相机服务
    if [ ! -f "$PAUSE" ] && [ ! -f "$PIDF" ]; then
      systemctl restart qmmf-server 2>/dev/null
      sleep 3
    fi
    continue
  fi

  rm -rf $TMP; mkdir -p $TMP
  # 720p@5fps 常驻，负载很低；3A 有充足时间收敛
  gst-launch-1.0 -q \
    qtiqmmfsrc camera=0 sensor-mode=9 frc-mode=1 \
      control-mode=auto exposure-mode=1 iso-mode=0 adrc=true shdr=true ! \
    "video/x-raw(memory:GBM),format=NV12,width=1280,height=720,framerate=5/1" ! \
    djicamc2venc control-rate=disable quant-i-frames=10 quant-p-frames=12 ! \
    h265parse ! avdec_h265 ! videoconvert ! videoscale add-borders=false ! \
    "video/x-raw,format=RGB,width=470,height=264,pixel-aspect-ratio=1/1" ! \
    multifilesink location=$TMP/f_%03d.raw max-files=2 >/tmp/pv.err 2>&1 &
  GP=$!
  GPPID=$GP

  # 等第一帧出现
  i=0
  while [ $i -lt 20 ]; do
    sleep 1
    [ -s "$TMP/f_00.raw" ] && break
    i=$((i+1))
  done

  # 持续把最新帧搬到固定路径
  while kill -0 $GP 2>/dev/null; do
    latest=$(ls -t $TMP/f_*.raw 2>/dev/null | head -1)
    if [ -n "$latest" ] && [ -s "$latest" ]; then
      sz=$(stat -c %s "$latest")
      if [ "$sz" -ge "$EXPECT" ]; then
        head -c $EXPECT "$latest" > $OUT.tmp 2>/dev/null && mv -f $OUT.tmp $OUT 2>/dev/null
        date +%s%N > /tmp/reccam-preview.stamp
      fi
    fi
    sleep 1
  done

  wait $GP 2>/dev/null
  GPPID=""
  FAIL=$((FAIL+1))
  echo "[pv] pipeline died (fail=$FAIL) $(tail -1 /tmp/pv.err 2>/dev/null | cut -c1-80)" >> $SC/reccam.log
  killall -9 gst-launch-1.0 2>/dev/null
  # 连续失败就重拉相机服务
  if [ $FAIL -ge 3 ]; then
    systemctl restart qmmf-server 2>/dev/null
    FAIL=0
    sleep 3
  else
    sleep 2
  fi
done