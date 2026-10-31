#!/bin/sh
# ============================================================================
#  clip.sh —— 剪贴板历史（本机没有 X11/Wayland 选区，这是"我们自己的"剪贴板）
#
#    clip.sh set <文字>        存一条（也支持 stdin: ... | clip.sh set -）
#    clip.sh list              列全部（每行 "序号|内容"，最新的在前）
#    clip.sh get <n>           取第 n 条原文
#    clip.sh del <n>           删第 n 条
#    clip.sh clear             清空
#    clip.sh count             条数
#    clip.sh export <n>        把第 n 条写到 /tmp/clip.txt（给 shell 脚本用）
#
#  ★ 现实约束：这台机的 weston 没有 wl_seat，没有系统级 clipboard 可挂。
#    所以这里的"历史"由我们自己的 UI 往里塞（AI 回答、系统信息、WiFi 密码），
#    再由 UI 取出粘贴。存到 SD 卡，重启不丢。
#  ★ 一行一条：换行/制表符压成空格，单条最多 300 字节（避免一条吃掉整个文件）
# ============================================================================

SC=/mnt/media_rw/emulated/StoryCam
DIR="$SC/clip"
HIST="$DIR/hist"
MAX=30

mkdir -p "$DIR" 2>/dev/null
touch "$HIST" 2>/dev/null

do_set() {
    _t=$1
    if [ "$_t" = "-" ]; then _t=$(cat); fi
    [ -n "$_t" ] || { echo "内容为空"; return 2; }
    # 压成一行 + 截断
    _t=$(printf '%s' "$_t" | tr '\n\r\t' '   ' | cut -c1-300)
    [ -n "$_t" ] || return 2
    # 去重（已存在就提到最前）
    grep -v -F -x -- "$_t" "$HIST" > "$HIST.tmp" 2>/dev/null
    { printf '%s\n' "$_t"; cat "$HIST.tmp"; } > "$HIST" 2>/dev/null
    rm -f "$HIST.tmp"
    # 截到 MAX 条
    head -n "$MAX" "$HIST" > "$HIST.tmp" 2>/dev/null && mv "$HIST.tmp" "$HIST"
    echo "已保存 ($(wc -l < "$HIST" | tr -d ' ') 条)"
}

do_list() {
    _n=0
    while IFS= read -r _l; do
        _n=$(( _n + 1 ))
        printf '%d|%s\n' "$_n" "$_l"
    done < "$HIST"
}

do_get() {
    [ -n "$1" ] || { echo "用法: clip.sh get <n>"; return 2; }
    sed -n "$1p" "$HIST"
}

do_del() {
    [ -n "$1" ] || return 2
    sed "$1d" "$HIST" > "$HIST.tmp" 2>/dev/null && mv "$HIST.tmp" "$HIST"
    echo "已删除第 $1 条"
}

do_export() {
    [ -n "$1" ] || return 2
    sed -n "$1p" "$HIST" > /tmp/clip.txt 2>/dev/null
    echo "/tmp/clip.txt <- 第 $1 条"
}

case "${1:-list}" in
    set)    shift; do_set "${1:--}" ;;
    list)   do_list ;;
    get)    shift; do_get "$1" ;;
    del)    shift; do_del "$1" ;;
    count)  wc -l < "$HIST" | tr -d ' ' ;;
    clear)  : > "$HIST"; echo "已清空" ;;
    export) shift; do_export "$1" ;;
    *)      sed -n '4,15p' "$0" ;;
esac
