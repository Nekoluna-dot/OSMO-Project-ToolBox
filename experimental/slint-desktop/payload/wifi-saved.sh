#!/bin/sh
# wifi-saved.sh list | forget <ssid> | psk <ssid>
# manages the persistent saved-networks file (the same wpa_supplicant.conf the
# DJI UI uses, so saved networks survive reboots and switching kernels).
CONF=/data/misc/wifi/wpa_supplicant.conf

case "$1" in
list)
    [ -f "$CONF" ] || exit 0
    grep -oE 'ssid="[^"]*"' "$CONF" 2>/dev/null | sed 's/^ssid="//;s/"$//'
    ;;
psk)
    [ -f "$CONF" ] || exit 0
    python3 - "$CONF" "$2" <<'PY'
import sys
conf, want = sys.argv[1], sys.argv[2]
lines = open(conf).read().splitlines()
cur, found = None, False
for l in lines:
    s = l.strip()
    if s == "network={":
        cur = {}
    elif s == "}":
        if cur and cur.get("ssid") == want:
            print(cur.get("psk", ""))
            found = True
            break
        cur = None
    elif cur is not None and "=" in s:
        k, v = s.split("=", 1)
        cur[k] = v.strip('"')
PY
    ;;
forget)
    [ -f "$CONF" ] || exit 0
    python3 - "$CONF" "$2" <<'PY'
import sys
conf, want = sys.argv[1], sys.argv[2]
lines = open(conf).read().splitlines()
out, i = [], 0
while i < len(lines):
    l = lines[i]
    if l.strip() == "network={":
        block = [l]; i += 1
        while i < len(lines) and lines[i].strip() != "}":
            block.append(lines[i]); i += 1
        if i < len(lines):
            block.append(lines[i]); i += 1
        if any(('ssid="%s"' % want) in b for b in block):
            continue
        out.extend(block)
    else:
        out.append(l); i += 1
open(conf, "w").write("\n".join(out) + ("\n" if out else ""))
print("forgot", want)
PY
    ;;
*)
    echo "usage: wifi-saved.sh list|forget <ssid>|psk <ssid>"
    ;;
esac
