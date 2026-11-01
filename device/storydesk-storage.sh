#!/bin/sh
# Opt-in ext4 image on the SD card. Never format an existing image.
set -eu
IMAGE=${STORYDESK_IMAGE:-/mnt/media_rw/emulated/StoryCam/storydesk-apps.ext4}
TARGET=${STORYDESK_MOUNT:-/data/storydesk}
SIZE=${STORYDESK_IMAGE_SIZE:-2G}
LOCK=${STORYDESK_STORAGE_LOCK:-/run/storydesk-storage.lock}

exec 9>"$LOCK"
flock -n 9 || { echo 'Another storage operation is running' >&2; exit 1; }

is_ours() {
    mountpoint -q "$TARGET" 2>/dev/null && mount | grep -F "$IMAGE on $TARGET type ext4 " >/dev/null
}

case "${1:-}" in
    prepare)
        if [ -e "$IMAGE" ] || [ -L "$IMAGE" ]; then
            echo 'Image already exists; refusing to overwrite' >&2; exit 1
        fi
        mkdir -p "$(dirname "$IMAGE")"
        tmp="$IMAGE.new.$$"
        trap 'rm -f "$tmp"' EXIT HUP INT TERM
        truncate -s "$SIZE" "$tmp"
        mkfs.ext4 -q -F "$tmp"
        # Hard-link publication is unavailable on exFAT; flock serializes our own writers.
        [ ! -e "$IMAGE" ] && [ ! -L "$IMAGE" ] || { echo 'Image appeared during creation' >&2; exit 1; }
        mv "$tmp" "$IMAGE"
        trap - EXIT HUP INT TERM
        echo "Created $IMAGE"
        ;;
    mount)
        if mountpoint -q "$TARGET" 2>/dev/null; then
            is_ours || { echo 'Mountpoint occupied by another filesystem' >&2; exit 1; }
            echo 'Already mounted'; exit 0
        fi
        [ -f "$IMAGE" ] && [ ! -L "$IMAGE" ] || { echo 'Image missing or unsafe' >&2; exit 1; }
        mkdir -p "$TARGET"
        # Refuse to hide pre-existing files in the root filesystem.
        [ -z "$(ls -A "$TARGET")" ] || { echo 'Mountpoint is not empty' >&2; exit 1; }
        mount -t ext4 -o loop,exec,noatime "$IMAGE" "$TARGET"
        is_ours || { echo 'Unexpected mounted filesystem' >&2; exit 1; }
        mkdir -p "$TARGET/apps"
        ;;
    unmount)
        if mountpoint -q "$TARGET" 2>/dev/null; then
            is_ours || { echo 'Refusing to unmount another filesystem' >&2; exit 1; }
            umount "$TARGET"
        fi
        ;;
    status)
        is_ours && echo mounted || { echo unmounted; exit 1; }
        ;;
    *) echo "Usage: $0 {prepare|mount|unmount|status}" >&2; exit 2 ;;
esac
