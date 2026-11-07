#!/bin/bash
# PC/WSL only, as root. All downloads and package installation happen here.
# build-rootfs.sh BASE.tar.xz OUTPUT.tar.gz [BUILD_DIRECTORY]
set -euo pipefail
base=$1 out=$2 root=${3:-/root/storycam-debian-build}
[[ $root == /root/storycam-debian-* ]] || { echo 'use a dedicated /root/storycam-debian-* build directory'; exit 1; }
mkdir -p "$root"
if [[ ! -f $root/etc/debian_version ]]; then tar -xpf "$base" -C "$root"; fi
cleanup() { for p in dev/pts dev proc sys; do umount "$root/$p" 2>/dev/null || true; done; }
trap cleanup EXIT
mkdir -p "$root"/{dev/pts,proc,sys}
mount --bind /dev "$root/dev"
mount --bind /dev/pts "$root/dev/pts"
mount -t proc proc "$root/proc"
mount --bind /sys "$root/sys"
rm -f "$root/etc/resolv.conf"
cp /etc/resolv.conf "$root/etc/resolv.conf"
# Keep the release of the supplied, trusted Debian rootfs, not a silent upgrade.
codename=$(chroot "$root" sh -c '. /etc/os-release; echo "$VERSION_CODENAME"')
case "$codename" in bookworm|trixie) ;; *) echo "unsupported Debian release: $codename"; exit 1;; esac
mkdir -p "$root/etc/apt/sources.list.d"
for f in "$root"/etc/apt/sources.list.d/*.sources "$root"/etc/apt/sources.list.d/*.list; do
  [[ ! -f $f ]] || mv "$f" "$f.disabled-storycam"
done
cat >"$root/etc/apt/sources.list" <<EOF
deb https://mirrors.tuna.tsinghua.edu.cn/debian $codename main contrib non-free non-free-firmware
deb https://mirrors.tuna.tsinghua.edu.cn/debian $codename-updates main contrib non-free non-free-firmware
deb https://mirrors.tuna.tsinghua.edu.cn/debian-security $codename-security main contrib non-free non-free-firmware
EOF
# Never start service daemons on the PC or camera during package installation.
printf '#!/bin/sh\nexit 101\n' > "$root/usr/sbin/policy-rc.d"
chmod 755 "$root/usr/sbin/policy-rc.d"
run() { chroot "$root" /usr/bin/env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin DEBIAN_FRONTEND=noninteractive "$@"; }
run apt-get -o Acquire::Retries=3 update
run apt-get install -y --no-install-recommends xfce4-session xfwm4 xfdesktop4 xfce4-panel thunar xfce4-terminal xwayland weston dbus-x11 x11-xserver-utils xinput xdotool onboard fonts-noto-cjk python3 python3-xlib pulseaudio-utils libasound2-plugins alsa-utils gstreamer1.0-pulseaudio ca-certificates chromium codeblocks fcitx5 fcitx5-chinese-addons
run apt-get clean
mkdir -p "$root/etc/chromium.d"
cat > "$root/etc/chromium.d/99-storycam" <<'EOF'
export CHROMIUM_FLAGS="$CHROMIUM_FLAGS --no-sandbox --ozone-platform=x11 --disable-gpu --disable-dev-shm-usage"
EOF
mkdir -p "$root/root/.config/xfce4/xfconf/xfce-perchannel-xml" "$root/root/Desktop"
cat > "$root/root/.config/xfce4/xfconf/xfce-perchannel-xml/xfwm4.xml" <<'EOF'
<?xml version="1.0" encoding="UTF-8"?><channel name="xfwm4" version="1.0"><property name="general" type="empty"><property name="use_compositing" type="bool" value="false"/></property></channel>
EOF
# Debian shares the host network/BlueZ over its system bus; do NOT run another
# NetworkManager, bluetoothd, systemd or udev inside this chroot.
cat > "$root/root/Desktop/Return-to-StoryCam.desktop" <<'EOF'
[Desktop Entry]
Type=Application
Name=Return to StoryCam
Name[zh_CN]=返回相机桌面
Exec=sh -c "touch /run/storycam/exit"
Icon=system-log-out
Terminal=false
EOF
chmod +x "$root/root/Desktop/Return-to-StoryCam.desktop"
run dpkg --audit
cleanup
trap - EXIT
mkdir -p "$(dirname "$out")"
tar --numeric-owner --one-file-system -czpf "$out.partial" -C "$root" .
mv "$out.partial" "$out"
sha256sum "$out" > "$out.sha256"
echo "ROOTFS_READY=$out"
