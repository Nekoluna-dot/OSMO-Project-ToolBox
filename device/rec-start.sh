#!/bin/sh
# rec-start.sh <w> <h> <fps> <qi> <qp> <exposure_ns> <iso-mode> <sharpness> <contrast>
#
# 录制管线。要点：
#   1) qmmf-server 是 systemd 服务，只能用 systemctl 管理，killall 会和 systemd 抢
#   2) 8K 每帧 47.5MB 连续内存，CMA 只有 616MB。前一次测试若残留进程没退干净，
#      CmaFree 会掉到 0，8K 录几秒就会被 SIGKILL。所以启动前必须：
#        - 清理所有 gst/preview 残留
#        - 等 CMA 恢复到安全水位（>=120MB）
#   3) 预览进程必须先让路，否则抢相机导致 "Failed to Open Camera"
ST=/tmp/reccam.status
PID=/tmp/reccam.pid
PAUSE=/tmp/reccam.pause
OUTDIR=/mnt/media_rw/emulated/DCIM
LOG=/tmp/rec-gst.log

W=${1:-3840}; H=${2:-2160}; FPS=${3:-30}
QI=${4:-6}; QP=${5:-8}
EXP=${6:-0}; ISO=${7:-0}
SHARP=${8:-3}; CONTRAST=${9:-3}

[ -f "$PID" ] && kill -0 "$(cat $PID 2>/dev/null)" 2>/dev/null && { echo "busy|已经在录了" > $ST; exit 1; }

cma_free() { grep CmaFree /proc/meminfo 2>/dev/null | awk '{print int($2/1024)}'; }

# ---- 1) 让预览让路并清理残留 ----
echo $$ > $PAUSE
pkill -TERM -f rec-preview 2>/dev/null
sleep 2
pkill -9 -f rec-preview 2>/dev/null
killall -9 gst-launch-1.0 2>/dev/null
sleep 1

# ---- 2) 相机服务交给 systemd ----
systemctl stop dji_camera3 2>/dev/null
systemctl stop dji_media 2>/dev/null
sleep 1
systemctl restart qmmf-server 2>/dev/null
sleep 3
if ! pidof qmmf-server >/dev/null; then
  echo "error|qmmf-server 起不来" > $ST
  rm -f $PAUSE
  exit 1
fi

# ---- 3) 等 CMA 回到安全水位（8K 尤其重要）----
echo "preparing|等 CMA" > $ST
# CMA 门槛按实测标定：
#   8K 需要 47.5MB/帧，实测 89MB 空闲即可稳定录 60 秒；
#   4K 需要 11.9MB/帧，30MB 足够。
i=0
NEED=$([ "$W" -ge 7000 ] && echo 72 || echo 32)
while [ $i -lt 25 ]; do
  F=$(cma_free)
  if [ -n "$F" ] && [ "$F" -ge "$NEED" ]; then
    # 连续 2 秒达标才继续，避免抓到瞬时峰值
    sleep 1
    F2=$(cma_free)
    [ -n "$F2" ] && [ "$F2" -ge "$NEED" ] && break
  fi
  sleep 1
  i=$((i+1))
done
F=$(cma_free)
if [ "${F:-0}" -lt "$NEED" ]; then
  echo "error|内存不足（CMA 仅 ${F}MB，8K 需 ${NEED}MB）· 请重启相机后再试" > $ST
  rm -f $PAUSE
  systemctl stop qmmf-server 2>/dev/null
  exit 1
fi

# ---- 4) 画面调节参数 ----
TUNE=""
[ "$SHARP" -gt 0 ] 2>/dev/null && TUNE="$TUNE sharpness=$SHARP"
[ "$CONTRAST" -gt 0 ] 2>/dev/null && TUNE="$TUNE contrast=$CONTRAST"

EXPPROPS="control-mode=auto adrc=true shdr=true"
if [ "$EXP" -gt 0 ] 2>/dev/null; then
  EXPPROPS="$EXPPROPS exposure-mode=0 manual-exposure-time=$EXP"
  [ "$ISO" -gt 0 ] 2>/dev/null && EXPPROPS="$EXPPROPS iso-mode=$ISO"
else
  EXPPROPS="$EXPPROPS exposure-mode=1 iso-mode=0"
fi

STAMP=$(date +%Y%m%d_%H%M%S)
BASE=REC_${STAMP}_${W}x${H}_${FPS}fps
TS=$OUTDIR/$BASE.ts
MP4=$OUTDIR/$BASE.mp4
echo "recording $W $H $FPS" > $ST

# ---- 5) 录制（leaky queue 防止编码器卡顿时缓冲堆爆）----
# 录 TS：MPEG-TS 是流式格式，即使进程被 SIGKILL，已写入的部分仍然可播。
# （实测：mp4 崩溃后 91MB 全废；ts 崩溃后 7.2 秒完整可解码）
gst-launch-1.0 -e -q \
  qtiqmmfsrc camera=0 sensor-mode=9 frc-mode=1 $EXPPROPS $TUNE ! \
  "video/x-raw(memory:GBM),format=NV12,width=$W,height=$H,framerate=$FPS/1" ! \
  djicamc2venc idr-interval=30 control-rate=disable \
                quant-i-frames=$QI quant-p-frames=$QP ! \
  h265parse ! queue max-size-buffers=8 leaky=2 ! mpegtsmux ! filesink location=$TS > $LOG 2>&1 &
GPID=$!
echo $GPID > $PID
wait $GPID

# ---- 6) 收尾 ----
systemctl stop qmmf-server 2>/dev/null
rm -f $PID $PAUSE

FINAL=""
if [ -s "$TS" ] && [ "$(stat -c %s "$TS")" -gt 100000 ]; then
  # 转封装成 MP4（纯流拷贝，不重编码）。失败就保留 TS。
  echo "remuxing|正在转封装 MP4" > $ST
  if timeout -s INT 180 gst-launch-1.0 -e -q \
       filesrc location="$TS" ! tsdemux ! h265parse ! mp4mux ! filesink location="$MP4" >/tmp/remux.log 2>&1 \
     && [ -s "$MP4" ]; then
    rm -f "$TS"
    FINAL="$MP4"
  else
    rm -f "$MP4"
    FINAL="$TS"
  fi
fi

if [ -n "$FINAL" ]; then
  SZ=$(stat -c %s "$FINAL")
  # ffprobe 数真实帧数：gst-discoverer 对 TS 会把 30fps 误报成 25fps
  NB=$(ffprobe -v error -select_streams v:0 -count_frames \
        -show_entries stream=nb_read_frames -of csv=p=0 "$FINAL" 2>/dev/null)
  DU=$(ffprobe -v error -show_entries format=duration -of csv=p=0 "$FINAL" 2>/dev/null)
  BR=$(ffprobe -v error -show_entries format=bit_rate -of csv=p=0 "$FINAL" 2>/dev/null)
  if [ -n "$NB" ] && [ -n "$DU" ] && [ "$DU" != "0" ]; then
    FPS=$(awk -v n="$NB" -v d="$DU" 'BEGIN{printf "%.1f", n/d}')
    FR="${FPS} fps"
  else
    FR="?"
  fi
  DUR=$(awk -v d="${DU:-0}" 'BEGIN{printf "%d:%05.2f", int(d/60), d-int(d/60)*60}')
  echo "done|$FINAL|$SZ|$FR|$DUR|$(( ${BR:-0} / 1000000 ))" > $ST
else
  ERR=$(grep -iE 'ERROR|Failed' $LOG 2>/dev/null | head -1 | cut -c1-70)
  echo "error|${ERR:-无输出}" > $ST
fi