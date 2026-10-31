#!/bin/sh
# volume.sh get | set <0-100>
#
# The desktop sets the volume through PulseAudio.  Chrome plays through
# PulseAudio and (with flat-volumes, the default) an app can move the global
# sink volume, which is why an ALSA-only setting appeared to be lost as soon as
# Chrome made a sound.  The desktop also re-asserts the value periodically.
#
# PulseAudio's percentage already follows the perceptual (cubic) curve, so it is
# the linear-feeling control.  The codec's own mixer cannot go below ~31%, so 0
# is expressed as mute instead.
apply_level() {
    v="$1"
    for s in `pactl list short sinks 2>/dev/null | cut -f2`; do
        if [ "$v" = "0" ]; then
            pactl set-sink-mute "$s" 1 >/dev/null 2>&1
        else
            pactl set-sink-volume "$s" "$v%" >/dev/null 2>&1
            pactl set-sink-mute "$s" 0 >/dev/null 2>&1
        fi
    done
}

current_level() {
    pactl list sinks 2>/dev/null | grep -m1 'Volume:' | sed -n 's/.* \([0-9][0-9]*\)%.*/\1/p'
}

set_all() {
    v="$1"
    # PulseAudio syncs the sink level from the hardware mixer, so open the mixer
    # fully first (that fires one sync to 100%) and only then write the level.
    amixer sset Master 100% >/dev/null 2>&1
    apply_level "$v"
    # that sync can also land a moment later and clobber the value: verify once
    sleep 0.3
    cur=`current_level`
    if [ "$v" != "0" ] && [ -n "$cur" ] && [ "$cur" != "$v" ]; then
        amixer sset Master 100% >/dev/null 2>&1
        apply_level "$v"
    fi
}

case "$1" in
get)
    current_level
    ;;
set)
    set_all "$2"
    ;;
*)
    echo "usage: volume.sh get | set <0-100>"
    ;;
esac
