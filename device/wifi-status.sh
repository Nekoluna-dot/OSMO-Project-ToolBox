#!/bin/sh
# wifi-status.sh — 一行状态：UP <ssid> <ip> <dbm> / DOWN
SSID=$(/usr/sbin/wpa_cli -i wlan0 status 2>/dev/null | grep '^ssid=' | cut -d= -f2-)
IP=$(ip -4 addr show wlan0 2>/dev/null | grep -oE 'inet [0-9.]+' | head -1 | cut -d' ' -f2)
SIG=$(iw dev wlan0 link 2>/dev/null | grep 'signal:' | head -1 | awk '{print $2}')
if [ -n "$SSID" ] && [ -n "$IP" ]; then
  echo "UP $SSID $IP ${SIG:-?}"
else
  echo "DOWN"
fi
