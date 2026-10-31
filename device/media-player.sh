#!/bin/sh
# media-player.sh start <file> [video|audio] | stop | status | info <file>
#
# Backend for the desktop gallery.  gst-play-1.0 does the decoding; it needs a
# TTY for its key commands, so it runs under script(1) with a FIFO as stdin.
#   /tmp/media.out : gst-play stdout, the UI parses "0:00:12.3 / 0:01:15.0"
#   /tmp/media.cmd : write one key per line (" ", "q", arrow escapes)
#   /tmp/media.pid : pid of the script(1) wrapper
SC=/mnt/media_rw/emulated/StoryCam
OUT=/tmp/media.out
CMD=/tmp/media.cmd
PID=/tmp/media.pid

stop_player() {
    if [ -f "$PID" ]; then
        kill "$(cat "$PID")" 2>/dev/null
        rm -f "$PID"
    fi
    pkill -f '[g]st-play-1.0' 2>/dev/null
    rm -f "$CMD"
}

case "$1" in
stop)
    stop_player
    ;;
status)
    if [ -f "$PID" ] && kill -0 "$(cat "$PID")" 2>/dev/null; then
        echo "RUNNING"
    else
        echo "STOPPED"
    fi
    ;;
info)
    # full media info for the UI (duration, codecs, resolution, bitrate)
    [ -f "$2" ] || exit 1
    timeout 20 gst-discoverer-1.0 "$2" 2>&1
    ;;
start)
    file="$2"
    mode="$3"
    [ -f "$file" ] || { echo "no such file"; exit 1; }
    stop_player
    rm -f "$OUT"
    mkfifo "$CMD"
    # hold the writer side open ourselves: otherwise gst-play sees EOF when the
    # UI closes its own write handle and quits immediately
    exec 3<>"$CMD"
    if [ "$mode" = "audio" ]; then
        VS=fakesink
        EXTRA=""                     # interactive: the UI drives play/pause/seek
    else
        VS=waylandsink
        EXTRA="--no-interactive"     # a video plays to the end and exits by itself
    fi
    WAYLAND_DISPLAY=wayland-1 setsid script -q -c \
        "gst-play-1.0 $EXTRA --audiosink=pulsesink --videosink=$VS '$file'" /dev/null \
        < "$CMD" > "$OUT" 2>&1 &
    echo $! > "$PID"
    sleep 1
    echo "started $mode $(cat "$PID" 2>/dev/null)"
    ;;
*)
    echo "usage: media-player.sh start <file> [video|audio] | stop | status | info <file>"
    ;;
esac
