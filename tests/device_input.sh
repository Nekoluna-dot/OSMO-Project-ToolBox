#!/bin/sh
# Explicitly opt-in synthetic input test driver. No stable eventN assumptions.
set -eu
cmd=${1:?}; side=${2:-main}
find_dev() {
    for file in /sys/class/input/event*/device/name; do
        name=$(cat "$file")
        case "$side:$name" in
            main:cyttsp5_mt|main:fts_ts_3269|small:fts_ts|keys:gpio-keys)
                e=${file%/device/name}; echo "/dev/input/${e##*/}"; return;;
        esac
    done
    return 1
}
if [ "$cmd" = key ]; then
    side=keys; dev=$(find_dev)
    case "$2" in QS) code=357;; PHOTO) code=355;; *) exit 2;; esac
    sendevent "$dev" 1 "$code" "$3"; sendevent "$dev" 0 0 0
    exit
fi
dev=$(find_dev)
pos() {
    x=$1 y=$2
    if [ "$side" = main ]; then x=$((400-$2)); y=$1; fi
    sendevent "$dev" 3 53 "$x"; sendevent "$dev" 3 54 "$y"
}
press() {
    sendevent "$dev" 3 47 0; sendevent "$dev" 3 57 "$$"
    pos "$1" "$2"; sendevent "$dev" 1 330 1; sendevent "$dev" 0 0 0
}
release() { sendevent "$dev" 3 57 -1; sendevent "$dev" 1 330 0; sendevent "$dev" 0 0 0; }
case "$cmd" in
    tap) press "$3" "$4"; sleep .12; release;;
    press) press "$3" "$4";;
    move) pos "$3" "$4"; sendevent "$dev" 0 0 0;;
    release) release;;
    swipe)
        press "$3" "$4"
        i=1
        while [ "$i" -le 10 ]; do pos "$(($3+($5-$3)*i/10))" "$(($4+($6-$4)*i/10))"; sendevent "$dev" 0 0 0; sleep .025; i=$((i+1)); done
        release;;
    *) exit 2;;
esac
