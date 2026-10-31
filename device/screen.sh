#!/bin/sh
# ============================================================================
#  screen.sh —— 主屏 / 副屏 背光控制（全项目唯一的屏幕背光入口）
#
#    screen.sh status                 两块屏当前亮度 + 用的是哪两个节点
#    screen.sh bright main|sub|both <0-255>
#    screen.sh off    main|sub|both   关屏（记住关之前的亮度）
#    screen.sh on     main|sub|both   开屏（恢复记忆的亮度）
#    screen.sh toggle main|sub|both
#    screen.sh test                   依次黑 2 秒，用眼睛确认哪个节点是哪块屏
#    screen.sh setmap main=panelX sub=panelY | setmap swap
#
#  ★ 硬件事实（本机实测，2026-10-31）：
#      面板原生 400x712 竖屏（DSI-1），weston.ini 里 transform=rotate-270
#      转成 712x400 横屏在用；副屏 DSI-2 是 342x342 正方形。
#      背光节点只有两个：panel0-backlight / panel1-backlight，**固件没有文档**
#      说明谁是谁。weston 报的 backlight_current 是它自己缓存的，写 sysfs 后
#      不变；actual_brightness 恒为 0（驱动不维护）—— 两个都不能当判据。
#      所以只能 screen.sh test 用眼睛看，再 setmap 存下来。
#
#  ★★ 主屏是 AMOLED（visionox RM690C0）：把 brightness 写 0 之后 sysfs 读回
#     确实是 0、也没有进程把它写回，但**屏幕看着还亮着** —— 这块屏把 0 钳到
#     了最低亮度。真正让它黑掉的是 UI 自己把整屏画成纯黑（AMOLED 上纯黑=不
#     发光）。所以「息屏」= 本脚本写 0 + UI 画黑，两者缺一不可；
#     命令行单独跑 screen.sh off main 只会写硬件，屏不会真的黑。
# ============================================================================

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
SC=/mnt/media_rw/emulated/StoryCam

# 状态目录沿用桌面自己的目录（已在 SD 卡上，device/screen.map 不会丢）
STATE="$SC"
SAVED="$STATE/screen.saved"
MAPF="$STATE/screen.map"

map_get() {
    [ -f "$MAPF" ] || return 0
    sed -n "s/^$1=//p" "$MAPF" 2>/dev/null | head -1
}

MAIN=${MAIN_BL:-$(map_get main)}
SUB=${SUB_BL:-$(map_get sub)}
[ -n "$MAIN" ] || MAIN=panel0-backlight
[ -n "$SUB" ]  || SUB=panel1-backlight

get() {
    [ -e "$BL/$1/brightness" ] || return 1
    cat "$BL/$1/brightness" 2>/dev/null
}

# ★ 写不存在的路径是**静默失败**的，会让调用方以为成功 -> 先判存在
put() {
    [ -e "$BL/$1/brightness" ] || { echo "  [!!] 背光节点不存在: $BL/$1" >&2; return 1; }
    echo "$2" > "$BL/$1/brightness" 2>/dev/null
    dcs "$1" "$2"          # 真正生效的那一发
}

# ★ 所有内部变量一律用带前缀的长名字：POSIX sh 的函数没有作用域，短变量名在
#   调用链上互相覆盖。踩过一次：save_one() 里的 n 覆盖了 do_off() 循环变量的
#   n，于是 put "$n" 0 写到了 /sys/class/backlight/<亮度值>/brightness ——
#   路径不存在 -> 静默失败 -> 界面上的「息屏」按了完全没反应。
save_one() {
    _sv_v=$(get "$1")
    [ -n "$_sv_v" ] || return 0
    [ "$_sv_v" = "0" ] && return 0            # 已经是灭的，别把 0 当原始亮度
    mkdir -p "$STATE" 2>/dev/null
    touch "$SAVED" 2>/dev/null
    grep -v "^$1 " "$SAVED" > "$SAVED.tmp" 2>/dev/null && mv "$SAVED.tmp" "$SAVED"
    echo "$1 $_sv_v" >> "$SAVED"
    return 0
}

saved_of() {
    [ -f "$SAVED" ] || { echo ""; return 0; }
    awk -v k="$1" '$1==k {print $2}' "$SAVED" 2>/dev/null | head -1
}

dev_of() {
    case "$1" in
        main|m) echo "$MAIN" ;;
        sub|s)  echo "$SUB" ;;
        *)      echo "" ;;
    esac
}

expand() {
    case "$1" in
        main|m)     echo "$MAIN" ;;
        sub|s)      echo "$SUB" ;;
        both|all|*) echo "$MAIN $SUB" ;;
    esac
}

main_max() { cat "$BL/$MAIN/max_brightness" 2>/dev/null || echo 255; }
sub_max()  { cat "$BL/$SUB/max_brightness" 2>/dev/null || echo 255; }

do_bright() {
    [ -n "$2" ] || { echo "用法: screen.sh bright <main|sub|both> <0-255>"; return 2; }
    _br_v=$2
    [ "$_br_v" -lt 0 ] && _br_v=0
    for _br_n in $1; do
        _br_max=$(cat "$BL/$_br_n/max_brightness" 2>/dev/null || echo 255)
        [ "$_br_v" -gt "$_br_max" ] && _br_v=$_br_max
        [ "$_br_v" -gt 0 ] && save_one "$_br_n"
        put "$_br_n" "$_br_v" && echo "  $_br_n -> $_br_v/$_br_max"
    done
}

do_off() {
    for _dn in $1; do
        save_one "$_dn"
        put "$_dn" 0
        echo "  关屏: $_dn (原亮度 $(saved_of "$_dn"))"
    done
}

do_on() {
    for _dn in $1; do
        _on_v=$(saved_of "$_dn")
        [ -n "$_on_v" ] || _on_v=153          # 没记录过就给个中等亮度
        put "$_dn" "$_on_v" && echo "  开屏: $_dn -> $_on_v"
    done
}

do_toggle() {
    for _tg_n in $1; do
        _tg_c=$(get "$_tg_n")
        if [ "$_tg_c" = "0" ]; then do_on "$_tg_n"; else do_off "$_tg_n"; fi
    done
}

CMD="${1:-status}"
[ $# -gt 0 ] && shift

case "$CMD" in
status|st)
    echo "映射: main=$MAIN  sub=$SUB$( [ -f "$MAPF" ] || echo '  [map 文件不存在，用的默认值]')"
    echo "main=$MAIN v=$(get "$MAIN")/$(main_max)"
    echo "sub=$SUB v=$(get "$SUB")/$(sub_max)"
    echo "关前记录: $MAIN=$(saved_of "$MAIN") $SUB=$(saved_of "$SUB")"
    ;;

bright)      do_bright "$(expand "${1:-both}")" "$2" ;;
off)         do_off    "$(expand "${1:-both}")" ;;
on)          do_on     "$(expand "${1:-both}")" ;;
toggle)      do_toggle "$(expand "${1:-both}")" ;;

setmap)
    [ $# -gt 0 ] || { echo "用法: screen.sh setmap main=panelX sub=panelY | setmap swap"; return 2; }
    case "$1" in
    swap) _m_t=$MAIN; MAIN=$SUB; SUB=$_m_t ;;
    *)
        for _m_a in "$@"; do
            case "$_m_a" in
                main=*) MAIN=${_m_a#main=} ;;
                sub=*)  SUB=${_m_a#sub=}  ;;
            esac
        done ;;
    esac
    mkdir -p "$STATE" 2>/dev/null
    printf 'main=%s\nsub=%s\n' "$MAIN" "$SUB" > "$MAPF"
    echo "已保存映射 -> $MAPF"; echo "  main=$MAIN"; echo "  sub=$SUB"
    ;;

test)
    echo "依次黑屏 2 秒。★ 请记住: 第一次黑的是哪块屏?"
    echo "--- 1) 现在黑 MAIN ($MAIN) ---"
    save_one "$MAIN"; put "$MAIN" 0; sleep 2; do_on "$MAIN"
    sleep 1
    echo "--- 2) 现在黑 SUB ($SUB) ---"
    save_one "$SUB"; put "$SUB" 0; sleep 2; do_on "$SUB"
    echo
    echo "如果第 1 次黑的就是主屏(大屏 712x400) -> 映射正确"
    echo "如果第 1 次黑的是副屏(小方屏 342x342) -> 执行:"
    echo "    sh $SC/screen.sh setmap swap"
    ;;

*)
    sed -n '3,26p' "$0"
    ;;
esac
