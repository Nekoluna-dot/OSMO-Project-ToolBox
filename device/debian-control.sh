#!/bin/sh
# Experimental native Debian lifecycle/configuration. No eval of config files.
set -eu
SC=/mnt/media_rw/emulated/StoryCam
ST=/run/storycam-debian
CFG=$SC/debian-settings.cfg
mkdir -p "$ST/control"
get() { sed -n "s/^$1=//p" "$CFG" 2>/dev/null | head -1 || :; }
settings() {
    cores=$(get cores); case "$cores" in all|little|big|custom) ;; *) cores=all;; esac
    mhz=$(get mhz); case "$mhz" in ''|*[!0-9]*) mhz=0;; esac
    [ "$mhz" -le 4000 ] || mhz=0
    swap=$(get swap); case "$swap" in 0|1|2|4|8) ;; *) swap=4;; esac
    gov=$(get governor); case "$gov" in schedutil|performance|powersave|walt|conservative) ;; *) gov=schedutil;; esac
}
restore() {
    # Restore the original online set before cpufreq. Do not briefly wake
    # originally-offline cores: hotplug itself resets this firmware's limits.
    # Read-only/unsupported/offline nodes never abort other restores.
    if [ -f "$ST/perf.saved" ]; then
        while IFS='=' read -r path val; do case "$path" in /sys/devices/system/cpu/cpu*/online) [ "$(cat "$path")" = "$val" ] || echo "$val" > "$path" 2>/dev/null || :;; esac; done < "$ST/perf.saved"
        while IFS='=' read -r path val; do
            case "$path" in
                /sys/devices/system/cpu/cpufreq/policy*/scaling_governor) echo "$val" > "$path" 2>/dev/null || :;;
                /sys/devices/system/cpu/cpufreq/policy*/scaling_min_freq) echo 0 > "$path" 2>/dev/null || :;;
            esac
        done < "$ST/perf.saved"
        while IFS='=' read -r path val; do
            case "$path" in
                /sys/devices/system/cpu/cpufreq/policy*/scaling_max_freq) echo "$val" > "$path" 2>/dev/null || :;;
            esac
        done < "$ST/perf.saved"
        while IFS='=' read -r path val; do
            case "$path" in /sys/devices/system/cpu/cpufreq/policy*/scaling_min_freq) echo "$val" > "$path" 2>/dev/null || :;; esac
        done < "$ST/perf.saved"
        while IFS='=' read -r path val; do
            case "$path" in /proc/sys/vm/swappiness) echo "$val" > "$path" 2>/dev/null || :;; esac
        done < "$ST/perf.saved"
        rm -f "$ST/perf.saved"
    fi
}
case "${1:-status}" in
status)
    settings
    sh "$SC/debian-image.sh" status
    echo "cores=$cores"; echo "mhz=$mhz"; echo "swap=$swap"; echo "governor=$gov"
    echo "mask=$(get mask)"
    echo "governors=$(cat /sys/devices/system/cpu/cpufreq/policy0/scaling_available_governors)"
    awk '/\/dev\/zram/ {print "zram_kib=" $3 ", used_kib=" $4 ", priority=" $5}' /proc/swaps
    [ ! -f "$ST/result" ] || cat "$ST/result"
    ;;
cycle)
    exec 7>"$ST/config.lock"; flock -x 7
    settings
    case "${2:-}" in
        cores) case "$cores" in all) cores=little;; little) cores=big;; *) cores=all;; esac;;
        mhz) case "$mhz" in 0) mhz=1200;; 1200) mhz=1800;; 1800) mhz=2400;; 2400) mhz=3200;; *) mhz=0;; esac;;
        swap) case "$swap" in 0) swap=1;; 1) swap=2;; 2) swap=4;; 4) swap=8;; *) swap=0;; esac;;
        governor)
            gov=$(python3 - "$gov" <<'PY'
import glob, sys
sets = [set(open(p).read().split()) for p in glob.glob('/sys/devices/system/cpu/cpufreq/policy*/scaling_available_governors')]
gs = sorted(set.intersection(*sets))
print(gs[(gs.index(sys.argv[1])+1)%len(gs)] if sys.argv[1] in gs else gs[0])
PY
);;
        *) exit 2;;
    esac
    printf 'cores=%s\nmhz=%s\nswap=%s\ngovernor=%s\n' "$cores" "$mhz" "$swap" "$gov" > "$CFG.tmp"
    mask=$(get mask)
    if [ "${2:-}" != cores ] && [ -n "$mask" ]; then echo "mask=$mask" >> "$CFG.tmp"; fi
    mv "$CFG.tmp" "$CFG"
    ;;
set) exec python3 "$SC/debian-performance.py" set "${2:?}" "${3:?}";;
toggle) exec python3 "$SC/debian-performance.py" toggle "${2:?}";;
resize)
    echo 'result=resizing; do not interrupt' > "$ST/result"
    if sh "$SC/debian-image.sh" resize "${2:?MiB required}" > "$ST/resize.log" 2>&1; then
        echo 'result=resize complete' > "$ST/result"
    else echo 'result=resize failed; see /run/storycam-debian/resize.log' > "$ST/result"; exit 1; fi
    ;;
start) systemctl start --no-block storycam-debian.service;;
stop) systemctl stop --no-block storycam-debian.service;;
request-stop)
    pid=$(systemctl show storycam-debian.service -p MainPID --value)
    : > "$ST/control/exit"
    i=0
    while [ "$pid" -gt 0 ] && kill -0 "$pid" 2>/dev/null && [ "$i" -lt 80 ]; do sleep .1; i=$((i+1)); done
    ;;
launch)
    systemctl start storycam-debian.service
    while systemctl is-active --quiet storycam-debian.service; do sleep 1; done
    ;;
migrate)
    echo 'result=migrating' > "$ST/result"
    dest=$(sh "$SC/debian-image.sh" status | sed -n 's/^location=//p')
    if [ "$dest" = sd ]; then dest=internal; else dest=sd; fi
    if sh "$SC/debian-image.sh" migrate "$dest" > "$ST/migration.log" 2>&1; then
        echo 'result=migration complete' > "$ST/result"
    else echo 'result=migration failed; see /run/storycam-debian/migration.log' > "$ST/result"; exit 1; fi
    ;;
run)
    exec 8>"$ST/operation.lock"; flock -n -x 8 || { echo 'another Debian operation running'; exit 1; }
    settings
    : > "$ST/perf.saved"
    for path in /proc/sys/vm/swappiness /sys/devices/system/cpu/cpu[0-9]*/online /sys/devices/system/cpu/cpufreq/policy*/scaling_governor /sys/devices/system/cpu/cpufreq/policy*/scaling_min_freq /sys/devices/system/cpu/cpufreq/policy*/scaling_max_freq; do
        [ ! -r "$path" ] || printf '%s=%s\n' "$path" "$(cat "$path")" >> "$ST/perf.saved"
    done
    # Preserve live core set by default; explicit modes allow opt-in hotplug.
    if [ "$cores" = little ] || [ "$cores" = big ]; then
        for path in /sys/devices/system/cpu/cpu[1-9]*/online; do
            n=${path%/online}; n=${n##*cpu}; value=1
            if [ "$cores" = little ] && [ "$n" -ge 3 ]; then value=0; fi
            if [ "$cores" = big ] && [ "$n" -lt 3 ]; then value=0; fi
            echo "$value" > "$path" 2>/dev/null || :
        done
    fi
    for p in /sys/devices/system/cpu/cpufreq/policy*; do
        if grep -qw "$gov" "$p/scaling_available_governors"; then echo "$gov" > "$p/scaling_governor" 2>/dev/null || :; fi
        if [ "$mhz" -gt 0 ]; then
            min=$(cat "$p/cpuinfo_min_freq"); max=$(cat "$p/cpuinfo_max_freq"); v=$((mhz * 1000))
            [ "$v" -ge "$min" ] || v=$min; [ "$v" -le "$max" ] || v=$max
            echo "$min" > "$p/scaling_min_freq" 2>/dev/null || :
            echo "$v" > "$p/scaling_max_freq" 2>/dev/null || :
        fi
    done
    python3 "$SC/debian-performance.py" apply
    python3 "$SC/debian-performance.py" zram
    # Favour compressed RAM before lower-priority flash swap, without resetting
    # the firmware's active zram or bypassing thermal management.
    echo 100 > /proc/sys/vm/swappiness
    : > "$ST/running"; rm -f "$ST/control/exit" "$ST/result"
    if systemctl is-active --quiet secondary-ui; then touch "$ST/secondary-was-on"; systemctl stop secondary-ui; fi
    # Keep QS available inside Debian (short=blank, long=menu).
    rm -f "$ST/control/qs-menu"
    if ! systemctl is-active --quiet qs; then touch "$ST/qs-started"; systemctl start qs; fi
    # Session mounts are private; no guest init/udev/network manager is started.
    exec unshare -m sh "$SC/debian-session.sh" "$swap"
    ;;
recover)
    if [ -f "$ST/swap-loop" ]; then
        loop=$(cat "$ST/swap-loop")
        case "$loop" in /dev/loop[0-9]*)
            swapoff "$loop" 2>/dev/null || :
            if ! grep -q "^$loop " /proc/swaps; then losetup -d "$loop" 2>/dev/null || :; rm -f "$ST/swap-loop"; fi
            ;;
        esac
    fi
    restore
    rm -f "$ST/running"
    if [ -f "$ST/secondary-was-on" ]; then rm -f "$ST/secondary-was-on"; if systemctl is-active --quiet desktop-ui; then systemctl start --no-block secondary-ui || :; fi; fi
    rm -f "$ST/control/qs-menu"
    if systemctl is-active --quiet desktop-ui && [ -f "$SC/qs-enabled" ]; then
        systemctl start --no-block qs || :
    elif [ -f "$ST/qs-started" ]; then systemctl stop --no-block qs || :; fi
    rm -f "$ST/qs-started" "$ST/qs-was-on"
    ;;
*) exit 2;;
esac
