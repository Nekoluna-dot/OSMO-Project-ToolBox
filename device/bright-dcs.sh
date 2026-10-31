#!/bin/sh
# bright-dcs.sh —— 通过 DSI 调试口给面板发亮度（危险，读 docs/display-brightness.md 再用）
#
#   sh bright-dcs.sh 120          # 主屏
#   sh bright-dcs.sh 120 sub      # 副屏
#
# ★★ 硬规则（踩过：一次黑屏 + 整机重启）：
#   · **永远不发送 0**。0x51 0x00 会让 RM690C0 进黑屏态，0x51 0xFF 也拉不回来，
#     只有断电重启能恢复 —— 所以这里把下限钳在 30。
#   · 不要顺手发 0x29 / 0x13 之类，长度字节写错会破坏面板状态机。
#   · 一次只改一个值，肉眼看结果。
FLOOR=30

V=$1
WHICH=${2:-main}
[ -n "$V" ] || { echo "用法: sh bright-dcs.sh <30-255> [main|sub]"; exit 2; }
case "$V" in *[!0-9]*) echo "亮度必须是数字"; exit 2 ;; esac
[ "$V" -lt "$FLOOR" ] && { echo "拒绝发送 $V：下限是 $FLOOR（0 会把面板打进黑屏）"; exit 2; }
[ "$V" -gt 255 ] && V=255

case "$WHICH" in
    main|m) TX=/sys/kernel/debug/dri/0/DSI-1/tx_cmd; BL=/sys/class/backlight/panel0-backlight/brightness ;;
    sub|s)  TX=/sys/kernel/debug/dri/0/DSI-2/tx_cmd; BL=/sys/class/backlight/panel1-backlight/brightness ;;
    *)      echo "第二个参数只能是 main / sub"; exit 2 ;;
esac

[ -e "$TX" ] || { echo "没有 $TX —— debugfs 没挂：mount -t debugfs none /sys/kernel/debug"; exit 1; }

HEX=$(printf '%02X' "$V")
printf '51 01 %s' "$HEX" > "$TX" || { echo "写 $TX 失败"; exit 1; }
[ -e "$BL" ] && echo "$V" > "$BL" 2>/dev/null

echo "已发送 DCS 0x51 = $V (0x$HEX) -> $WHICH"
echo "核对: dmesg | grep 'Command requested' | tail -1"
