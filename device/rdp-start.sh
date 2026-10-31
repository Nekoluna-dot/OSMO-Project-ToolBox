#!/bin/sh
# Start (or restart) the RDP backend for the desktop front end.
#   rdp-start.sh [width] [height]
# The helper reads $SC/rdp.cfg for host/user/pass; width/height override it and
# are also what the remote session is asked to use.
SC=/mnt/media_rw/emulated/StoryCam
W=${1:-1280}
H=${2:-720}

pkill -f '[r]dp-client --config' 2>/dev/null
sleep 0.3
rm -f /tmp/rdp-input /tmp/rdp.status

# The root filesystem is read-only, and FreeRDP keeps its certificate store in
# $HOME/.config/freerdp: without a writable HOME the security negotiation dies
# with "certificate store initialization failed".
export HOME=/tmp
mkdir -p /tmp/.config

# --fit makes the helper publish a 712x400 image so the UI does a 1:1 blit
LD_LIBRARY_PATH=$SC/rdp-libs nohup "$SC/rdp-client" \
    --config "$SC/rdp.cfg" --fit 712x400 > /tmp/rdp-client.log 2>&1 &
echo $! > /tmp/rdp.pid
sleep 1
echo -n "rdp-client pid: "; cat /tmp/rdp.pid
echo -n "status: "; cat /tmp/rdp.status 2>/dev/null
