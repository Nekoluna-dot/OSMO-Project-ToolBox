#!/bin/sh
# Read-only capture wrapper. No service/config/output/property changes.
# All arguments are forwarded to capture.py. Default: new device-local run.
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
if [ "$#" -eq 0 ]; then
    set -- --output "/mnt/media_rw/emulated/StoryCam/external-display-captures/$(date -u +%Y%m%dT%H%M%SZ)-$$" --seconds 300
fi
exec python3 "$HERE/capture.py" "$@"
