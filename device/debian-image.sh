#!/bin/sh
# Only manages StoryCam's NEW image. Never discovers/opens debian.img or deb.img.
set -eu
SC=/mnt/media_rw/emulated/StoryCam
SD=/mnt/media_rw/sd/StoryCam
STATE=/run/storycam-debian
ROOT=$STATE/root
CFG=$SC/debian-image-location
NAME=storycam-debian-v1.img
mkdir -p "$STATE" "$ROOT"
# Status must stay responsive while a multi-minute copy owns the write lock.
if [ "${1:-status}" != status ]; then
    exec 9>"$STATE/image.lock"
    flock -x 9
fi
mounted() { awk -v p="$1" '$2 == p { found=1 } END { exit !found }' /proc/mounts; }
media_ready() {
    case "$1" in sd) mounted /mnt/media_rw/sd;; internal) mounted /mnt/media_rw/emulated;; *) return 1;; esac
}
image_for() { case "$1" in sd) echo "$SD/$NAME";; internal) echo "$SC/$NAME";; *) return 1;; esac; }
location() {
    loc=sd
    if [ -f "$CFG" ]; then IFS= read -r loc < "$CFG" || :; fi
    case "$loc" in sd|internal) echo "$loc";; *) echo sd;; esac
}
idle_lock() {
    exec 8>"$STATE/operation.lock"
    flock -n -x 8 || { echo 'Debian running or storage operation in progress' >&2; exit 1; }
    [ ! -f "$STATE/running" ] || { echo 'Debian session is running' >&2; exit 1; }
    mounted "$ROOT" && { echo 'unmount Debian first' >&2; exit 1; }
    return 0
}
space() {
    avail=$(df -Pk "$1" | awk 'END {print $4}')
    [ "$avail" -ge "$2" ] || { echo 'not enough free space (including safety margin)' >&2; exit 1; }
}
case "${1:-status}" in
status)
    loc=$(location); img=$(image_for "$loc")
    echo "location=$loc"
    if media_ready "$loc" && [ -f "$img" ]; then
        echo "image=$img"
        echo "size_mib=$(($(stat -c %s "$img") / 1048576))"
    else echo 'image=missing'; fi
    if [ -f "$STATE/running" ]; then echo 'running=yes'; else echo 'running=no'; fi
    ;;
create)
    idle_lock
    dest=${2:-sd}; archive=${3:?rootfs archive required}; size=${4:-16384}
    case "$size" in ''|*[!0-9]*) exit 2;; esac
    [ "$size" -ge 64 ] && [ "$size" -le 16384 ] || exit 2
    media_ready "$dest" || { echo 'destination media is not mounted' >&2; exit 1; }
    [ -f "$archive" ] || exit 1
    img=$(image_for "$dest"); [ ! -e "$img" ] || { echo 'new StoryCam image already exists; refusing to replace' >&2; exit 1; }
    mkdir -p "$(dirname "$img")"
    space "$(dirname "$img")" "$((size * 1024 + 524288))"
    tmp="$img.partial"
    [ ! -e "$tmp" ] || { echo 'partial image exists; inspect before retrying' >&2; exit 1; }
    cleanup() { umount "$ROOT" 2>/dev/null || :; rm -f "$tmp"; }
    trap cleanup EXIT
    trap 'exit 1' HUP INT TERM
    truncate -s "${size}M" "$tmp"
    mkfs.ext4 -q -F -m 0 -L StoryCamDebian "$tmp"
    mount -t ext4 -o loop,noatime "$tmp" "$ROOT"
    tar --numeric-owner -xpf "$archive" -C "$ROOT"
    [ -f "$ROOT/etc/debian_version" ] && [ -x "$ROOT/bin/sh" ] || { echo 'invalid Debian rootfs' >&2; exit 1; }
    # Native ARM64 binary must actually execute on the device.
    [ "$(chroot "$ROOT" /usr/bin/dpkg --print-architecture)" = arm64 ]
    sync; umount "$ROOT"
    mv "$tmp" "$img"
    printf '%s\n' "$dest" > "$CFG.tmp"; mv "$CFG.tmp" "$CFG"; sync
    trap - EXIT HUP INT TERM
    echo "created=$img"
    ;;
mount)
    loc=$(location); media_ready "$loc" || { echo "storage not mounted: $loc" >&2; exit 1; }
    img=$(image_for "$loc"); [ -f "$img" ] || { echo 'StoryCam Debian image missing' >&2; exit 1; }
    mounted "$ROOT" && { echo 'already mounted' >&2; exit 1; }
    mount -t ext4 -o loop,noatime "$img" "$ROOT"
    if [ ! -f "$ROOT/etc/debian_version" ] || [ ! -x "$ROOT/bin/sh" ]; then umount "$ROOT"; exit 1; fi
    echo "$ROOT"
    ;;
umount) mounted "$ROOT" || exit 0; umount "$ROOT";;
resize)
    idle_lock
    size=${2:?target MiB required}
    case "$size" in ''|*[!0-9]*) exit 2;; esac
    [ "$size" -ge 64 ] && [ "$size" -le 1048576 ] || { echo 'size must be 64..1048576 MiB' >&2; exit 2; }
    loc=$(location); media_ready "$loc" || { echo 'storage is not mounted' >&2; exit 1; }
    img=$(image_for "$loc"); [ -f "$img" ] || exit 1
    # Never resize an image attached in another namespace, even if a stale
    # session marker was removed. resize2fs itself also checks mount state.
    [ -z "$(losetup -j "$img")" ] || { echo 'image has an active loop device' >&2; exit 1; }
    command -v resize2fs >/dev/null
    old=$(stat -c %s "$img"); target=$((size * 1048576))
    [ "$old" != "$target" ] || { echo 'size unchanged'; exit 0; }
    rc=0; e2fsck -f -p "$img" || rc=$?
    [ "$rc" -le 1 ] || { echo "filesystem check failed: $rc" >&2; exit 1; }
    if [ "$target" -gt "$old" ]; then
        space "$(dirname "$img")" "$(((target - old) / 1024 + 524288))"
        truncate -s "$target" "$img"
        resize2fs "$img" "${size}M"
    else
        # Shrink the filesystem FIRST. If it cannot fit (including the guest
        # swap file), resize2fs fails and the container file is never truncated.
        resize2fs "$img" "${size}M"
        sync
        truncate -s "$target" "$img"
    fi
    sync
    rc=0; e2fsck -f -p "$img" || rc=$?
    [ "$rc" -le 1 ] || exit 1
    echo "resized_mib=$size"
    ;;
migrate)
    idle_lock
    dest=${2:-}; case "$dest" in sd|internal) ;; *) exit 2;; esac
    src=$(location); [ "$src" != "$dest" ] || { echo 'already at destination'; exit 0; }
    media_ready "$src" && media_ready "$dest" || { echo 'source/destination media is not mounted' >&2; exit 1; }
    from=$(image_for "$src"); to=$(image_for "$dest")
    [ -f "$from" ] && [ ! -e "$to" ] || { echo 'missing source or existing destination; refusing to overwrite' >&2; exit 1; }
    mkdir -p "$(dirname "$to")"
    bytes=$(stat -c %s "$from"); space "$(dirname "$to")" "$((bytes / 1024 + 524288))"
    tmp="$to.partial"; [ ! -e "$tmp" ] || { echo 'partial migration exists' >&2; exit 1; }
    trap 'rm -f "$tmp"' EXIT
    trap 'exit 1' HUP INT TERM
    cp "$from" "$tmp"
    [ "$(sha256sum "$from" | awk '{print $1}')" = "$(sha256sum "$tmp" | awk '{print $1}')" ] || { echo 'checksum mismatch' >&2; exit 1; }
    sync; mv "$tmp" "$to"
    printf '%s\n' "$dest" > "$CFG.tmp"; mv "$CFG.tmp" "$CFG"; sync
    # Only the verified NEW StoryCam-owned source is removed after commit.
    rm "$from"
    trap - EXIT HUP INT TERM
    echo "migrated=$to"
    ;;
*) echo 'usage: debian-image.sh status|create sd|internal ROOTFS [MiB]|mount|umount|resize MiB|migrate sd|internal' >&2; exit 2;;
esac
