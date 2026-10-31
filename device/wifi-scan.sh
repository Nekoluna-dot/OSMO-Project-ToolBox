#!/bin/sh
# wifi-scan.sh — 扫周围 WiFi，输出到 /tmp/wifi-scan.out：SSID|dBm|SEC
# SEC: WPA2/WPA/OPEN
# iw 会把非 ASCII / 不可打印字节转义成 \xNN，这里解回真实字节（SSID 多为 UTF-8），
# 否则界面显示的是转义串，wpa_supplicant 也连不上中文 SSID。
OUT=/tmp/wifi-scan.out
echo "SCANNING" > $OUT
ip link set wlan0 up 2>/dev/null
sleep 1
timeout 25 iw dev wlan0 scan 2>/dev/null | WIFI_OUT=$OUT python3 -c '
import os, sys

OUT = os.environ["WIFI_OUT"]

def unescape(s):
    """iw prints non-ASCII bytes as backslash-x hex; turn them back into raw bytes."""
    out = bytearray()
    i = 0
    n = len(s)
    while i < n:
        c = s[i]
        if c == "\\" and s[i + 1:i + 2] == "x":
            try:
                out.append(int(s[i + 2:i + 4], 16))
                i += 4
                continue
            except ValueError:
                pass
        if c == "\\" and s[i + 1:i + 2] == "\\":
            out.append(0x5c)
            i += 2
            continue
        out.extend(c.encode("utf-8"))
        i += 1
    return out.decode("utf-8", "replace")

nets = {}
sig = None
ssid = None
rsn = False
wpa = False

def flush():
    global sig, ssid, rsn, wpa
    if ssid:
        # 同 SSID 多 BSS：取最强信号，安全级别取最高（WPA2 > WPA > OPEN）
        sec = "WPA2" if rsn else ("WPA" if wpa else "OPEN")
        rank = {"WPA2": 2, "WPA": 1, "OPEN": 0}
        old = nets.get(ssid)
        if old is None:
            nets[ssid] = [sig, sec]
        else:
            if sig is not None and (old[0] is None or sig > old[0]):
                old[0] = sig
            if rank.get(sec, 0) > rank.get(old[1], 0):
                old[1] = sec
    sig = ssid = None
    rsn = wpa = False

for line in sys.stdin:
    line = line.strip()
    if line.startswith("BSS "):
        flush()
    elif line.startswith("signal:"):
        try:
            sig = float(line.split()[1])
        except Exception:
            pass
    elif line.startswith("SSID:"):
        ssid = unescape(line[5:].strip())
    elif line.startswith("RSN:"):
        rsn = True
    elif line.startswith("WPA:"):
        wpa = True
flush()
items = sorted(nets.items(), key=lambda kv: -(kv[1][0] or -999))
with open(OUT, "wb") as f:
    f.write(("OK %d\n" % len(items)).encode("utf-8"))
    for s, v in items[:16]:
        f.write(("%s|%d|%s\n" % (s, int(v[0] or -99), v[1])).encode("utf-8"))
' 2>/dev/null || echo "FAIL scan" > $OUT
