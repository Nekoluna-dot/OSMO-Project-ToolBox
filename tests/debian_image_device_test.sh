#!/bin/sh
# All test media/state are private tmpfs, never the camera's real media.
# unshare -m sh debian_image_device_test.sh /tmp/debian-image.sh
set -eu
script=${1:?image manager path}
mount --make-rprivate /
tmp=$(mktemp -d /tmp/storycam-image-test.XXXXXX)
mkdir -p /run/storycam-debian
cleanup() {
    umount /run/storycam-debian/root 2>/dev/null || :
    umount /run/storycam-debian 2>/dev/null || :
    umount /mnt/media_rw/sd 2>/dev/null || :
    umount /mnt/media_rw/emulated 2>/dev/null || :
    rm -rf "$tmp"
}
trap cleanup EXIT
mount -t tmpfs -o size=160m tmpfs /mnt/media_rw/emulated
mount -t tmpfs -o size=160m tmpfs /mnt/media_rw/sd
mount -t tmpfs -o size=1m tmpfs /run/storycam-debian
mkdir -p /mnt/media_rw/sd/StoryCam /mnt/media_rw/emulated/StoryCam "$tmp/root"
# Sentinels stand in for user-owned legacy images. They must be ignored.
printf 'do not touch\n' > /mnt/media_rw/emulated/deb.img
printf 'do not touch\n' > /mnt/media_rw/sd/StoryCam/debian.img
sh "$script" status | grep 'image=missing'
img=/mnt/media_rw/sd/StoryCam/storycam-debian-v1.img
truncate -s 64M "$img"
mkfs.ext4 -q -F "$img"
mount -t ext4 -o loop "$img" "$tmp/root"
mkdir -p "$tmp/root/etc" "$tmp/root/bin"
echo 12 > "$tmp/root/etc/debian_version"
printf '#!/bin/sh\nexit 0\n' > "$tmp/root/bin/sh"
chmod 755 "$tmp/root/bin/sh"
umount "$tmp/root"
sh "$script" status | grep 'location=sd'
sh "$script" mount
if sh "$script" migrate internal; then echo 'migration while mounted succeeded!' >&2; exit 1; fi
sh "$script" umount
# Real migrations reserve 512MiB; tmpfs df must provide that in this fixture.
umount /mnt/media_rw/emulated
mount -t tmpfs -o size=768m tmpfs /mnt/media_rw/emulated
mkdir -p /mnt/media_rw/emulated/StoryCam
printf 'do not touch\n' > /mnt/media_rw/emulated/deb.img
sh "$script" migrate internal
[ ! -e "$img" ] && [ -f /mnt/media_rw/emulated/StoryCam/storycam-debian-v1.img ]
sh "$script" status | grep 'location=internal'
sh "$script" mount
sh "$script" umount
# Resize round trip: data must survive; shrinking below data must fail without
# truncating the image. Synthetic fixture only, not the user's rootfs.
sh "$script" resize 96
[ "$(stat -c %s /mnt/media_rw/emulated/StoryCam/storycam-debian-v1.img)" = 100663296 ]
sh "$script" mount
printf 'resize sentinel\n' > /run/storycam-debian/root/sentinel
dd if=/dev/zero of=/run/storycam-debian/root/blob bs=1M count=70 2>/dev/null
if sh "$script" resize 64; then echo 'mounted resize succeeded!' >&2; exit 1; fi
sh "$script" umount
if sh "$script" resize 64; then echo 'shrink below used data succeeded!' >&2; exit 1; fi
[ "$(stat -c %s /mnt/media_rw/emulated/StoryCam/storycam-debian-v1.img)" = 100663296 ]
sh "$script" mount
[ "$(cat /run/storycam-debian/root/sentinel)" = 'resize sentinel' ]
rm /run/storycam-debian/root/blob
sh "$script" umount
sh "$script" resize 64
sh "$script" mount
[ "$(cat /run/storycam-debian/root/sentinel)" = 'resize sentinel' ]
sh "$script" umount
if sh "$script" resize 32; then exit 1; fi
# Explicit refusal to overwrite a destination.
printf 'existing' > "$img"
if sh "$script" migrate sd; then echo 'destination overwrite succeeded!' >&2; exit 1; fi
[ "$(cat /mnt/media_rw/emulated/deb.img)" = 'do not touch' ]
[ "$(cat /mnt/media_rw/sd/StoryCam/debian.img)" = 'do not touch' ]
echo 'Debian image management tests passed'
