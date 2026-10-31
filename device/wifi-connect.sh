#!/bin/sh
# wifi-connect.sh SSID [PSK] — 连 WiFi，结果写 /tmp/wifi-conn.out：OK <ip> / FAIL <reason>
SSID="$1"
PSK="$2"
OUT=/tmp/wifi-conn.out
echo "CONNECTING $SSID" > $OUT
# 踢掉可能冲突的 DJI/旧守护
pkill -f 'wpa_supplicant.*wlan0' 2>/dev/null
pkill -f 'hostapd' 2>/dev/null
pkill -f 'udhcpc.*wlan0' 2>/dev/null
sleep 1
ip link set wlan0 up 2>/dev/null
sleep 1
if [ -z "$PSK" ]; then
  cat > /tmp/wpa-ui.conf <<EOF
ctrl_interface=/var/run/wpa_supplicant
update_config=1
network={
  ssid="$SSID"
  key_mgmt=NONE
}
EOF
else
  {
    echo "ctrl_interface=/var/run/wpa_supplicant"
    echo "update_config=1"
    /usr/sbin/wpa_passphrase "$SSID" "$PSK"
  } > /tmp/wpa-ui.conf 2>/dev/null || {
    echo "FAIL psk" > $OUT; exit 1
  }
fi
chmod 600 /tmp/wpa-ui.conf
/usr/sbin/wpa_supplicant -B -i wlan0 -c /tmp/wpa-ui.conf -D nl80211 2>/dev/null
sleep 3
# 等关联（最多 15s）
for i in $(seq 1 15); do
  st=$(/usr/sbin/wpa_cli -i wlan0 status 2>/dev/null | grep wpa_state= | cut -d= -f2)
  [ "$st" = "COMPLETED" ] && break
  sleep 1
done
[ "$st" = "COMPLETED" ] || { echo "FAIL assoc($st)" > $OUT; exit 1; }
/sbin/udhcpc -i wlan0 -q -t 4 -T 3 -n 2>/dev/null
IP=$(ip -4 addr show wlan0 2>/dev/null | grep -oE 'inet [0-9.]+' | head -1 | cut -d' ' -f2)
[ -n "$IP" ] || { echo "FAIL dhcp" > $OUT; exit 1; }
echo "OK $IP" > $OUT
