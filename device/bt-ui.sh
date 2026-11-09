#!/bin/sh
# Small host-side UI adapter for LVGL/Rust. Bluetooth discovery remains BSA.
SC=/mnt/media_rw/emulated/StoryCam
OUT=/tmp/storycam-bt
mkdir -p "$OUT"
case "$1" in
scan)
    rm -f "$OUT/scan.txt"
    python3 "$SC/bluetooth-bsa.py" scan-lines > "$OUT/scan.txt" 2>"$OUT/scan.err"
    rc=$?
    echo "$rc" > "$OUT/scan.rc"
    ;;
pair)
    echo "正在配对…" > "$OUT/pair.txt"
    python3 "$SC/bluetooth-bsa.py" pair "$2" > "$OUT/pair.json" 2>"$OUT/pair.err"
    if [ $? = 0 ]; then echo "请求已接受；认证未确认，不代表已连接" > "$OUT/pair.txt";
    else echo "配对失败；请让耳机保持配对模式" > "$OUT/pair.txt"; fi
    ;;
audio-status)
    pactl get-default-sink 2>/dev/null || echo "不可用"
    ;;
audio-next)
    pactl list short sinks 2>/dev/null | awk -F '\t' '{print $2}' > "$OUT/sinks.txt"
    count=$(wc -l < "$OUT/sinks.txt")
    [ "$count" -gt 0 ] || { echo "没有可用输出"; exit 1; }
    current=$(pactl get-default-sink 2>/dev/null)
    next=$(awk -v c="$current" 'p{print; exit} $0==c{p=1} END{if(!p)print ""}' "$OUT/sinks.txt")
    [ -n "$next" ] || next=$(head -1 "$OUT/sinks.txt")
    pactl set-default-sink "$next" 2>/dev/null || exit 1
    echo "$next"
    ;;
*) echo "usage: bt-ui.sh scan|pair <addr>|audio-status|audio-next"; exit 2;;
esac
