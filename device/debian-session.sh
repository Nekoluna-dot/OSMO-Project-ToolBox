#!/bin/sh
# Private mount namespace, invoked only by storycam-debian.service.
set -eu
SC=/mnt/media_rw/emulated/StoryCam
ST=/run/storycam-debian
root=$ST/root
swap_gb=${1:-4}
mount --make-rprivate /
sh "$SC/debian-image.sh" mount
children=''
cleanup() {
    trap - EXIT HUP INT TERM
    for pid in $children; do kill -TERM "-$pid" 2>/dev/null || kill "$pid" 2>/dev/null || :; done
    sleep .5
    for pid in $children; do kill -KILL "-$pid" 2>/dev/null || kill -KILL "$pid" 2>/dev/null || :; done
    for pid in $children; do wait "$pid" 2>/dev/null || :; done
    if [ -f "$ST/swap-loop" ]; then
        loop=$(cat "$ST/swap-loop")
        if swapoff "$loop"; then losetup -d "$loop" || :; rm -f "$ST/swap-loop"; fi
    fi
    umount -R "$root/dev" 2>/dev/null || :
    for p in run/storycam run/user/root run/dbus run/pulse sys proc; do umount "$root/$p" 2>/dev/null || :; done
    sh "$SC/debian-image.sh" umount || :
}
trap cleanup EXIT
trap 'exit 0' HUP INT TERM
[ -x "$root/usr/bin/weston" ] && [ -x "$root/usr/bin/Xwayland" ] || { echo 'guest desktop packages missing'; exit 1; }
mkdir -p "$root/proc" "$root/sys" "$root/dev" "$root/run/user/root" "$root/run/dbus" "$root/run/pulse" "$root/run/storycam"
mount -t proc proc "$root/proc"
mount --bind /sys "$root/sys"
mount --rbind /dev "$root/dev"
mount --make-rslave "$root/dev"
mount --bind /run/user/root "$root/run/user/root"
[ ! -d /run/dbus ] || mount --bind /run/dbus "$root/run/dbus"
[ ! -d /run/pulse ] || mount --bind /run/pulse "$root/run/pulse"
mount --bind "$ST/control" "$root/run/storycam"
rm -f "$root/etc/resolv.conf"; cp /etc/resolv.conf "$root/etc/resolv.conf"
if [ -e /etc/localtime ]; then rm -f "$root/etc/localtime"; cp -L /etc/localtime "$root/etc/localtime"; fi
cp "$SC/debian-input.py" "$root/usr/local/bin/storycam-input.py"
cp "$SC/debian-network-panel.py" "$root/usr/local/bin/storycam-network.py"
mkdir -p "$root/root/Desktop"
cat > "$root/root/Desktop/StoryCam-WiFi.desktop" <<'EOF'
[Desktop Entry]
Type=Application
Name=StoryCam Wi-Fi
Exec=python3 /usr/local/bin/storycam-network.py
Icon=network-wireless
Terminal=false
EOF
chmod 755 "$root/root/Desktop/StoryCam-WiFi.desktop"
mkdir -p "$root/etc/chromium.d"
cat > "$root/etc/chromium.d/99-storycam" <<'EOF'
# Debian is deliberately run as root; requested opt-out of Chromium sandbox.
export CHROMIUM_FLAGS="$CHROMIUM_FLAGS --no-sandbox --ozone-platform=x11 --disable-gpu --disable-dev-shm-usage"
EOF
cat > "$root/root/Desktop/Chromium.desktop" <<'EOF'
[Desktop Entry]
Type=Application
Name=Chromium
Exec=/usr/bin/chromium --no-sandbox --ozone-platform=x11 --disable-gpu --disable-dev-shm-usage %U
Icon=chromium
Terminal=false
EOF
chmod 755 "$root/root/Desktop/Chromium.desktop"
setsid python3 "$SC/debian-network-broker.py" > "$ST/network.log" 2>&1 &
children="$children $!"
# Allocate the swap file once, inside ext4. A loop device allows reliable
# swapoff from ExecStopPost even if the private mount namespace has exited.
if [ "$swap_gb" -gt 0 ]; then
    size=$((swap_gb * 1024))
    bytes=$((size * 1024 * 1024))
    actual=$(stat -c %s "$root/.storycam.swap" 2>/dev/null || echo 0)
    if [ "$actual" != "$bytes" ]; then
        avail=$(df -Pk "$root" | awk 'END {print $4}')
        [ "$avail" -ge "$((size * 1024 + 262144))" ] || { echo 'not enough guest disk space for swap'; exit 1; }
        rm -f "$root/.storycam.swap"
        dd if=/dev/zero of="$root/.storycam.swap" bs=1M count="$size" 2>/dev/null
        chmod 600 "$root/.storycam.swap"
    fi
    loop=$(losetup -f); losetup "$loop" "$root/.storycam.swap"
    echo "$loop" > "$ST/swap-loop"
    mkswap "$loop"; swapon -p 10 "$loop"
fi
run() {
    exec setsid chroot "$root" /usr/bin/env -i HOME=/root USER=root LOGNAME=root PATH=/usr/local/bin:/usr/bin:/bin \
        XDG_RUNTIME_DIR=/run/user/root WAYLAND_DISPLAY=wayland-debian DISPLAY=:79 \
        PULSE_SERVER=unix:/run/pulse/native DBUS_SYSTEM_BUS_ADDRESS=unix:path=/run/dbus/system_bus_socket \
        LANG=C.UTF-8 LIBGL_ALWAYS_SOFTWARE=1 GDK_BACKEND=x11 QT_QPA_PLATFORM=xcb NO_AT_BRIDGE=1 "$@"
}
# Black frame on the second output; stop the normal small-screen interaction.
printf 'enabled=0\ntimeout=0\n' > "$ST/black.cfg"
STORYCAM_SECONDARY_CONFIG="$ST/black.cfg" XDG_RUNTIME_DIR=/run/user/root WAYLAND_DISPLAY=wayland-1 setsid "$SC/secondary-ui" > "$ST/black.log" 2>&1 &
children="$children $!"
cat > "$root/run/storycam/weston.ini" <<'EOF'
[core]
xwayland=false
idle-time=0
[shell]
locking=false
startup-animation=none
animation=none
close-animation=none
panel-position=none
background-color=0xff101820
EOF
# A single 712x400 nested output isolates X11 from the camera's second output.
# Pixman + Xwayland SHM avoids unsupported guest GPU drivers.
run /usr/bin/env WAYLAND_DISPLAY=wayland-1 /usr/bin/weston --backend=wayland-backend.so --width=712 --height=400 --fullscreen --use-pixman --shell=desktop-shell.so --socket=wayland-debian --config=/run/storycam/weston.ini > "$ST/weston.log" 2>&1 &
w=$!; children="$children $w"
i=0
while [ ! -S /run/user/root/wayland-debian ]; do
    kill -0 "$w"; i=$((i+1)); [ "$i" -lt 80 ] || exit 1; sleep .1
done
run /usr/bin/Xwayland :79 -shm -ac -nolisten tcp -noreset > "$ST/xwayland.log" 2>&1 &
x=$!; children="$children $x"
i=0
while [ ! -S "$root/tmp/.X11-unix/X79" ]; do
    kill -0 "$x"; i=$((i+1)); [ "$i" -lt 80 ] || exit 1; sleep .1
done
run /usr/bin/dbus-run-session -- /usr/bin/xfce4-session > "$ST/xfce.log" 2>&1 &
session=$!; children="$children $session"
run /usr/bin/python3 /usr/local/bin/storycam-input.py > "$ST/input.log" 2>&1 &
input=$!; children="$children $input"
# Onboard makes the touchscreen-only desktop usable without a USB keyboard.
run /usr/bin/onboard --size=680x155 -x 16 -y 235 > "$ST/onboard.log" 2>&1 &
children="$children $!"
while kill -0 "$session" 2>/dev/null && kill -0 "$input" 2>/dev/null && kill -0 "$x" 2>/dev/null; do
    [ ! -e "$ST/control/exit" ] || break
    sleep 1
done
