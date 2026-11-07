#!/bin/sh
# Offline optional package update, in a private mount namespace with Debian stopped.
# unshare -m sh debian-update-packages.sh /media/path/packages
set -eu
SC=/mnt/media_rw/emulated/StoryCam
ST=/run/storycam-debian
root=$ST/root
packages=${1:?package directory}
mount --make-rprivate /
mkdir -p "$ST"
exec 8>"$ST/operation.lock"; flock -n -x 8
[ ! -f "$ST/running" ] || { echo 'stop Debian first' >&2; exit 1; }
sh "$SC/debian-image.sh" mount
cleanup() {
    umount -R "$root/dev" 2>/dev/null || :
    for p in proc sys tmp/storycam-packages; do umount "$root/$p" 2>/dev/null || :; done
    sh "$SC/debian-image.sh" umount || :
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
mkdir -p "$root/proc" "$root/sys" "$root/dev" "$root/tmp/storycam-packages"
mount -t proc proc "$root/proc"; mount --bind /sys "$root/sys"
mount --rbind /dev "$root/dev"; mount --make-rslave "$root/dev"
mount --bind "$packages" "$root/tmp/storycam-packages"
# Keep user configuration/subscriptions intact across a version downgrade.
chroot "$root" /bin/sh -c 'test ! -d /root/.config/clash-verge || test -e /root/.config/clash-verge.before-downgrade || cp -a /root/.config/clash-verge /root/.config/clash-verge.before-downgrade'
chroot "$root" /usr/bin/env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin DEBIAN_FRONTEND=noninteractive /bin/sh -c 'dpkg -i /tmp/storycam-packages/*.deb'
chroot "$root" /usr/bin/dpkg --audit
sync
