#!/bin/sh
# Unified desktop media backend. The VLC path is the normal backend; the
# GStreamer pipeline below is a deliberately separate fallback when the
# imported libVLC runtime is absent. Both write raw frames, so a codec/player
# crash cannot take down the LVGL/Slint desktop.
#
# Arguments: --file PATH --width N --height N --format BGRA|RGBA [--start S]
SC=/mnt/media_rw/emulated/StoryCam
R="$SC/vlc-runtime"
file=""; w=712; h=400; fmt=BGRA; start=0; audio=0; audio_opt=""; still_opt=""; control_opt=""
while [ $# -gt 0 ]; do
    case "$1" in
        --file) file=$2; shift 2;;
        --width) w=$2; shift 2;;
        --height) h=$2; shift 2;;
        --format) fmt=$2; shift 2;;
        --start) start=$2; shift 2;;
        --audio) audio=1; audio_opt=--audio; shift;;
        --still) still_opt=--still; shift;;
        --control) control_opt=$2; shift 2;;
        *) shift;;
    esac
done
[ -n "$file" ] || { echo "storycam-player: missing --file" >&2; exit 2; }
if [ -x "$SC/vlc-player" ] && [ -x "$R/lib/ld-linux-aarch64.so.1" ]; then
    export XDG_RUNTIME_DIR=/run/user/root
    export WAYLAND_DISPLAY=wayland-1
    export LD_LIBRARY_PATH="$R/usr/lib/aarch64-linux-gnu:$R/usr/lib/aarch64-linux-gnu/vlc:$R/usr/lib/aarch64-linux-gnu/pulseaudio:$R/lib/aarch64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
    export VLC_PLUGIN_PATH="$R/usr/lib/aarch64-linux-gnu/vlc/plugins"
    exec "$R/lib/ld-linux-aarch64.so.1" --library-path "$LD_LIBRARY_PATH" \
        "$SC/vlc-player" --file "$file" --width "$w" --height "$h" --format "$fmt" \
        --start "$start" "$audio_opt" "$still_opt" "$control_opt"
fi
# Fallback: the previous, already-installed GStreamer path.
if [ "$audio" = 1 ]; then
    exec gst-play-1.0 --audiosink=pulsesink --videosink=fakesink "$file"
fi
exec gst-launch-1.0 -q filesrc location="$file" ! decodebin ! videoconvert \
    ! "video/x-raw,format=$fmt,width=$w,height=$h" ! fdsink fd=1 sync=true
