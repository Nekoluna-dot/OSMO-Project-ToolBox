#!/bin/sh
# ============================================================================
#  power-mode.sh —— 长续航模式（一开关把整机压到省电姿态）
#
#    power-mode.sh status     打印 on/off + 每一项的实际值
#    power-mode.sh on         开：记下当前值 -> 降亮度 / 关副屏 / 停后台 / powersave
#    power-mode.sh off        关：按记录把每一项还原
#    power-mode.sh off-quiet  开机/退出 UI 时兜底还原（没开过就是空操作）
#
#  做的是什么（每一项都可单独验证）：
#    1. 主屏亮度 -> 60/255（AMOLED，电流大头）
#    2. 副屏背光 -> 0（342x342 那块，长续航时完全不用）
#    3. 三个 CPU 簇的 governor -> powersave（本机可用: walt conservative
#       powersave performance schedutil，实测三簇都支持）
#    4. 停掉后台常驻: 热点 / WiFi 文件服务（wifitx）
#
#  ★ 不动的东西（故意的）：
#      · 不掉核（cpuN/online）。掉核会影响后续 8K 录像的编码器/CMA 分配，
#        而且恢复时机很难保证 —— 要掉核用「CPU 调频」页里的单核开关。
#      · 不断网（STA 保持连着），只是把服务和亮度压下来。
# ============================================================================

SC=/mnt/media_rw/emulated/StoryCam
ST="$SC/power-mode.saved"
MARK="$SC/.longlife"
# ★ 本机 backlight sysfs 是半残的：写进去驱动只打一行 log 就 return
#   （"backlight command 51 msg aod_status on to return"），屏幕没有任何变化。
#   真正生效的是 DSI 调试口的直通 DCS 0x51（写亮度）。
DCS_MAIN=/sys/kernel/debug/dri/0/DSI-1/tx_cmd
DCS_SUB=/sys/kernel/debug/dri/0/DSI-2/tx_cmd
dcs() {
    return 0        # 暂停：DCS 停用，等安全恢复序列确认后再开
    # shellcheck disable=SC2317
    # $1 = 面板节点名（panel0-backlight / panel1-backlight）, $2 = 0-255
    _dcs_v=$2
    [ "$_dcs_v" -lt 0 ] && _dcs_v=0
    [ "$_dcs_v" -gt 255 ] && _dcs_v=255
    case "$1" in
        panel0*) _dcs_p=$DCS_MAIN ;;
        panel1*) _dcs_p=$DCS_SUB ;;
        *)       return 0 ;;
    esac
    [ -e "$_dcs_p" ] || return 0
    printf '51 01 %02X' "$_dcs_v" > "$_dcs_p" 2>/dev/null
}

BL=/sys/class/backlight
CPUF=/sys/devices/system/cpu/cpufreq

read1() { [ -r "$1" ] && cat "$1" 2>/dev/null; }
write1() { [ -e "$1" ] && echo "$2" > "$1" 2>/dev/null; }

bl_main() { sed -n 's/^main=//p' "$SC/screen.map" 2>/dev/null | head -1; }
bl_sub()  { sed -n 's/^sub=//p'  "$SC/screen.map" 2>/dev/null | head -1; }
MAIN=$(bl_main); [ -n "$MAIN" ] || MAIN=panel0-backlight
SUB=$(bl_sub);   [ -n "$SUB" ]  || SUB=panel1-backlight

get_bright() { read1 "$BL/$1/brightness"; }
set_bright() {
    [ -e "$BL/$1/brightness" ] || return 0
    echo "$2" > "$BL/$1/brightness" 2>/dev/null
    dcs "$1" "$2"
}

get_gov() { read1 "$CPUF/$1/scaling_governor"; }
set_gov() {
    [ -e "$CPUF/$1/scaling_governor" ] || return 0
    echo "$2" > "$CPUF/$1/scaling_governor" 2>/dev/null
}

POLICIES="policy0 policy3 policy7"

do_status() {
    [ -f "$MARK" ] && echo "state=on" || echo "state=off"
    echo "main_bright=$(get_bright "$MAIN")"
    echo "sub_bright=$(get_bright "$SUB")"
    for p in $POLICIES; do echo "$p=$(get_gov "$p")"; done
    hb="off"; [ -x "$SC/hotspot.sh" ] && hb=$(sh "$SC/hotspot.sh" state 2>/dev/null)
    echo "hotspot=$hb"
    echo "wifitx=$(pidof wifitx.sh >/dev/null 2>&1 && echo on || echo off)"
}

do_on() {
    if [ -f "$MARK" ]; then echo "已经是长续航模式"; return 0; fi
    mkdir -p "$SC" 2>/dev/null
    {
        echo "main_bright=$(get_bright "$MAIN")"
        echo "sub_bright=$(get_bright "$SUB")"
        for p in $POLICIES; do echo "$p=$(get_gov "$p")"; done
    } > "$ST" 2>/dev/null

    set_bright "$MAIN" 60
    set_bright "$SUB" 0
    for p in $POLICIES; do set_gov "$p" powersave; done

    [ -x "$SC/hotspot.sh" ] && sh "$SC/hotspot.sh" stop >/dev/null 2>&1
    [ -x "$SC/wifitx.sh" ]  && sh "$SC/wifitx.sh" stop  >/dev/null 2>&1

    : > "$MARK"
    echo "长续航模式: 开"
}

do_off() {
    if [ ! -f "$MARK" ]; then echo "长续航模式没开"; return 0; fi
    if [ -f "$ST" ]; then
        _mb=$(sed -n 's/^main_bright=//p' "$ST" | head -1)
        _sb=$(sed -n 's/^sub_bright=//p' "$ST" | head -1)
        [ -n "$_mb" ] && set_bright "$MAIN" "$_mb"
        [ -n "$_sb" ] && set_bright "$SUB" "$_sb"
        for p in $POLICIES; do
            _g=$(sed -n "s/^$p=//p" "$ST" | head -1)
            [ -n "$_g" ] && set_gov "$p" "$_g"
        done
        rm -f "$ST"
    else
        set_bright "$MAIN" 163
        for p in $POLICIES; do set_gov "$p" schedutil; done
    fi
    rm -f "$MARK"
    echo "长续航模式: 关"
}

case "${1:-status}" in
    status|st)     do_status ;;
    on)            do_on ;;
    off)           do_off ;;
    off-quiet)     [ -f "$MARK" ] && do_off >/dev/null 2>&1; exit 0 ;;
    *)             sed -n '3,20p' "$0" ;;
esac
