#!/bin/sh
# Offline camera provisioning. Build/download packages on the PC first with
# experimental/debian/build-rootfs.sh. Never runs apt on the camera.
set -eu
archive=${1:?PC-built Debian ARM64 rootfs archive required}
storage=${2:-sd}
exec sh /mnt/media_rw/emulated/StoryCam/debian-image.sh create "$storage" "$archive" 16384
