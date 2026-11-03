#!/bin/bash
# PC/WSL root only. Downloads a dependency-complete update for the built rootfs.
set -euo pipefail
root=${1:-/root/storycam-debian-build}
out=${2:?output archive}
case "$root" in /root/storycam-debian-*) ;; *) exit 2;; esac
cleanup() { for p in dev/pts dev proc sys; do umount "$root/$p" 2>/dev/null || true; done; }
trap cleanup EXIT
mount --bind /dev "$root/dev"
mount --bind /dev/pts "$root/dev/pts"
mount -t proc proc "$root/proc"
mount --bind /sys "$root/sys"
run() { chroot "$root" /usr/bin/env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin DEBIAN_FRONTEND=noninteractive "$@"; }
run apt-get update
run apt-get --download-only install -y --no-install-recommends chromium
mkdir -p "$(dirname "$out")"
tar -czf "$out" -C "$root/var/cache/apt/archives" .
sha256sum "$out" > "$out.sha256"
# The PC image used for future complete builds also gets the same packages.
run apt-get install -y --no-install-recommends chromium
run apt-get clean
