#!/bin/sh
# bt.sh - Bluetooth control for the StoryCam desktop (QTI BSA stack).
#
#   bt.sh grab                    take BT away from DJI (desktop start)
#   bt.sh release                 hand BT back to DJI (desktop exit)
#   bt.sh status                  BT state (socket / btapp get_state)
#   bt.sh scan                    inquiry scan; prints  NAME|ADDR|RSSI  lines
#   bt.sh pair <addr>             pair a device
#   bt.sh connect <addr>          connect audio (A2DP sink) to a paired device
#   bt.sh disconnect <addr>
#   bt.sh remember <addr> <name>  save a device to $MEM (auto-reconnect list)
#   bt.sh remembered              list remembered devices
#   bt.sh forget <addr>
#
# The BT chip (BCM43752) is driven by QTI bsa_server over /dev/ttyHS0 and is
# powered by GPIO 382 (same pin DJI's wms uses).  DJI's services own the stack
# normally; bt.sh stops them and brings up its own bsa_server.
MEM=/mnt/media_rw/emulated/StoryCam/bt-devices.json
BSA_DIR=/data/misc/bluetooth
SOCK=$BSA_DIR/bt-daemon-socket
FW=/vendor/firmware/BCM43752_001.003.006.0035.0045.hcd
GPIO=/sys/class/gpio/gpio382

bsa_up() {
  [ -S "$SOCK" ] && return 0
  pkill -9 bsa_server 2>/dev/null
  pkill -9 bt_bsa_app 2>/dev/null
  systemctl stop dji_bluetooth_service 2>/dev/null
  systemctl stop dji_wireless_mic 2>/dev/null
  sleep 1
  # power-cycle the chip so the patchram starts from a clean state
  if [ -d "$GPIO" ]; then
    echo 0 > "$GPIO/value" 2>/dev/null
    sleep 1
    echo 1 > "$GPIO/value" 2>/dev/null
    sleep 1
  fi
  rm -f "$SOCK"
  setsid bsa_server -d/dev/ttyHS0 -r15 -p"$FW" \
    -u"$BSA_DIR"/ -k"$BSA_DIR"/ble_local_keys -all=0 \
    >/tmp/bsa.log 2>&1 &
  i=0
  while [ $i -lt 25 ]; do
    [ -S "$SOCK" ] && return 0
    i=$((i + 1)); sleep 1
  done
  return 1
}

# run btapp with a command sequence (needs a PTY for line-buffered output and
# an open stdin so async BSA callbacks can arrive)
bt_run() {
  SEQ="$1"
  WAIT="$2"
  mkfifo /tmp/bt.fifo 2>/dev/null
  exec 3<>/tmp/bt.fifo
  script -q -c btapp /dev/null < /tmp/bt.fifo 2>&1 &
  APP=$!
  sleep 2
  printf '%s\n' "$SEQ" >&3
  sleep "$WAIT"
  exec 3>&-
  wait $APP 2>/dev/null
  pkill -x btapp 2>/dev/null
}

case "$1" in
grab)
  # keep a healthy DJI stack if present; otherwise bring up our own
  if [ -S "$SOCK" ]; then
    echo "reusing"
  else
    bsa_up || { echo "grab failed"; exit 1; }
    echo "grabbed"
  fi
  ;;
release)
  pkill -x btapp 2>/dev/null
  pkill -x bsa_server 2>/dev/null
  systemctl start dji_bluetooth_service 2>/dev/null
  systemctl start dji_wireless_mic 2>/dev/null
  echo "released"
  ;;
status)
  if [ -S "$SOCK" ]; then
    ST=$( { printf 'gap_menu\nget_state\nexit\nexit\n'; } | timeout 6 script -q -c btapp /dev/null 2>&1 | tr -d '\r' | grep -aE '^(ON|OFF)$' | tail -1 )
    echo "socket=up state=${ST:-?}"
  else
    echo "socket=down"
  fi
  ;;
scan)
  bsa_up || { echo "scan failed: bsa down"; exit 1; }
  OUT=$(bt_run 'gap_menu
inquiry' 15)
  OUT="$OUT
$(bt_run 'gap_menu
inquiry_list
exit
exit' 4)"
  echo "$OUT" | grep -aoE '[0-9A-F]{2}:[0-9A-F]{2}:[0-9A-F]{2}:[0-9A-F]{2}:[0-9A-F]{2}:[0-9A-F]{2}.*' | head -20
  ;;
pair)
  bsa_up || exit 1
  bt_run "gap_menu
pair $2" 12
  ;;
connect)
  bsa_up || exit 1
  bt_run "a2dp_sink_menu
connect $2" 10
  ;;
disconnect)
  bt_run "a2dp_sink_menu
disconnect $2" 8
  ;;
remember)
  ADDR="$2"; NAME="$3"
  [ -n "$ADDR" ] || { echo "usage: bt.sh remember <addr> <name>"; exit 1; }
  [ -f "$MEM" ] || echo "{}" > "$MEM"
  python3 - "$MEM" "$ADDR" "$NAME" <<'PY'
import json, sys
p, addr, name = sys.argv[1], sys.argv[2].upper(), sys.argv[3]
try:
    m = json.load(open(p))
except Exception:
    m = {}
m[addr] = name
json.dump(m, open(p, "w"), ensure_ascii=False, indent=1)
print("remembered", addr, name)
PY
  ;;
remembered)
  [ -f "$MEM" ] || { echo "(没有已保存的设备)"; exit 0; }
  python3 - "$MEM" <<'PY'
import json, sys
m = json.load(open(sys.argv[1]))
for a, n in m.items():
    print(n, a)
PY
  ;;
forget)
  [ -f "$MEM" ] || exit 0
  python3 - "$MEM" "$2" <<'PY'
import json, sys
m = json.load(open(sys.argv[1]))
m.pop(sys.argv[2].upper(), None)
json.dump(m, open(sys.argv[1], "w"), ensure_ascii=False, indent=1)
print("forgot", sys.argv[2])
PY
  ;;
*)
  echo "usage: bt.sh grab|release|status|scan|pair <addr>|connect <addr>|disconnect <addr>|remember <addr> <name>|remembered|forget <addr>"
  ;;
esac
