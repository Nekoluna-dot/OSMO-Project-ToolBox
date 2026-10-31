#!/bin/sh
# wifi-off.sh — 断开并交还（iface down，DJI 下次开 WiFi 自己会重起）
pkill -f 'wpa_supplicant.*wlan0' 2>/dev/null
pkill -f 'udhcpc.*wlan0' 2>/dev/null
sleep 1
ip link set wlan0 down 2>/dev/null
rm -f /tmp/wpa-ui.conf /tmp/wifi-conn.out
echo DOWN > /tmp/wifi-scan.out 2>/dev/null
echo OFF
