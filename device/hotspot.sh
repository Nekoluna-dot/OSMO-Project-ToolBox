#!/bin/sh
# ============================================================================
#  hotspot.sh —— 把 wlan0 切成 AP（热点），给手机/电脑直连用
#
#    hotspot.sh start [ssid] [pass]   开热点（不给参数用 /保存的/ 默认值）
#    hotspot.sh stop                  关热点，wlan0 回到 managed
#    hotspot.sh status                详细状态（给人看）
#    hotspot.sh state                 一行 on|off（给 UI 用）
#    hotspot.sh set ssid <name>       改热点名（保存在 $SC/hotspot.cfg）
#    hotspot.sh set pass <pass>       改密码（8~63 位，WPA2）
#    hotspot.sh rand                  换一个随机 8 位数字密码
#
#  ★ 为什么这样做：
#    本机 wlan0 单接口，STA（连路由器）和 AP（发热点）**不能同时**用。
#    开热点 = 主动断开当前 WiFi。适合「没有路由器、只想让手机连上相机」的场景，
#    配合 wifitx.sh（8899 端口的文件服务）就是完整的无线传输通道。
#    AP 模式本机实测支持: iw list -> * AP / * P2P-GO
#
#  ★ 依赖（本机都有）: hostapd / dnsmasq / iw / ip
#    不用 dnsmasq 的路由功能（没有上游），只发 DHCP。
# ============================================================================

SC=/mnt/media_rw/emulated/StoryCam
CFG="$SC/hotspot.cfg"
RUN=/tmp/hotspot
HAPD="$RUN/hostapd.conf"
HLOG="$RUN/hostapd.log"
DLOG="$RUN/dnsmasq.log"
IFACE=wlan0
NET=192.168.50
DNSMASQ=/usr/bin/dnsmasq
HOSTAPD=/usr/sbin/hostapd

mkdir -p "$RUN" 2>/dev/null

cfg_get() { [ -f "$CFG" ] && sed -n "s/^$1=//p" "$CFG" 2>/dev/null | head -1; }
cfg_set() {
    mkdir -p "$SC" 2>/dev/null
    touch "$CFG" 2>/dev/null
    grep -v "^$1=" "$CFG" > "$CFG.tmp" 2>/dev/null && mv "$CFG.tmp" "$CFG"
    echo "$1=$2" >> "$CFG"
}

SSID=${2:-$(cfg_get ssid)};  [ -n "$SSID" ] || SSID="Action5Pro"
PASS=${3:-$(cfg_get pass)};  [ -n "$PASS" ] || PASS="12345678"

is_on() {
    [ -f "$RUN/hostapd.pid" ] || return 1
    kill -0 "$(cat "$RUN/hostapd.pid" 2>/dev/null)" 2>/dev/null
}

do_state() { is_on && echo on || echo off; }

do_write_conf() {
    cat > "$HAPD" <<EOF
interface=$IFACE
driver=nl80211
ssid=$SSID
hw_mode=g
channel=6
ieee80211n=1
wmm_enabled=1
macaddr_acl=0
auth_algs=1
ignore_broadcast_ssid=0
wpa=2
wpa_passphrase=$PASS
wpa_key_mgmt=WPA-PSK
wpa_pairwise=CCMP
rsn_pairwise=CCMP
country_code=CN
EOF
}

do_start() {
    if is_on; then echo "热点已在运行: $SSID"; return 0; fi
    for f in "$HOSTAPD" "$DNSMASQ"; do
        [ -x "$f" ] || { echo "缺少 $f"; return 1; }
    done

    # 1) 先让位：断开 STA（wpa_supplicant / udhcpc），否则接口被它占着切不了
    pkill -f "wpa_supplicant.*$IFACE" 2>/dev/null
    pkill -f "udhcpc.*$IFACE" 2>/dev/null
    sleep 1

    # 2) 切成 AP
    ip link set "$IFACE" down 2>/dev/null
    iw dev "$IFACE" set type __ap 2>/dev/null
    ip link set "$IFACE" up 2>/dev/null
    ip addr flush dev "$IFACE" 2>/dev/null
    ip addr add $NET.1/24 dev "$IFACE" 2>/dev/null

    # 3) hostapd
    do_write_conf
    "$HOSTAPD" -B -P "$RUN/hostapd.pid" -f "$HLOG" "$HAPD" 2>"$RUN/hostapd.err"
    sleep 2
    if ! is_on; then
        echo "hostapd 启动失败:"; tail -5 "$HLOG" 2>/dev/null; cat "$RUN/hostapd.err" 2>/dev/null
        ip link set "$IFACE" down 2>/dev/null
        iw dev "$IFACE" set type managed 2>/dev/null
        ip link set "$IFACE" up 2>/dev/null
        return 1
    fi

    # 4) DHCP（没有上游，所以不配 NAT/forward）
    kill $(cat "$RUN/dnsmasq.pid" 2>/dev/null) 2>/dev/null
    "$DNSMASQ" --conf-file=/dev/null --pid-file="$RUN/dnsmasq.pid" \
        --interface="$IFACE" --bind-interfaces \
        --dhcp-range=$NET.10,$NET.99,255.255.255.0,12h \
        --dhcp-option=3,$NET.1 --dhcp-option=6,$NET.1 \
        --no-resolv --no-hosts --log-facility="$DLOG" 2>"$RUN/dnsmasq.err"

    echo "热点已开: SSID=$SSID  密码=$PASS  网关=$NET.1"
    echo "手机连上后浏览器打开 http://$NET.1:8899/ 取文件（需 wifitx.sh start）"
}

do_stop() {
    is_on || [ -f "$RUN/dnsmasq.pid" ] || { echo "热点没开"; return 0; }
    kill "$(cat "$RUN/hostapd.pid" 2>/dev/null)" 2>/dev/null
    kill "$(cat "$RUN/dnsmasq.pid" 2>/dev/null)" 2>/dev/null
    pkill -x hostapd 2>/dev/null
    pkill -f "dnsmasq.*$IFACE" 2>/dev/null
    sleep 1
    rm -f "$RUN/hostapd.pid" "$RUN/dnsmasq.pid"
    ip addr flush dev "$IFACE" 2>/dev/null
    ip link set "$IFACE" down 2>/dev/null
    iw dev "$IFACE" set type managed 2>/dev/null
    ip link set "$IFACE" up 2>/dev/null
    echo "热点已关（wlan0 回到 managed，去 WiFi 页重连路由器）"
}

do_status() {
    echo "state=$(do_state)"
    echo "ssid=$SSID"
    echo "pass=$PASS"
    echo "gw=$NET.1"
    echo "iface=$(iw dev "$IFACE" info 2>/dev/null | sed -n 's/.*type //p' | head -1)"
    # ★ 只有热点真的开着才去数客户端：managed 模式下 `station dump` 会把关联的
    #   路由器本身算一条，界面就会显示「已连 1 台」而其实没设备连进来。
    if is_on; then
        echo "clients=$(iw dev "$IFACE" station dump 2>/dev/null | grep -c '^Station')"
    else
        echo "clients=0"
    fi
}

case "${1:-status}" in
start)  do_start ;;
stop)   do_stop ;;
state)  do_state ;;
status) do_status ;;
set)
    case "$2" in
        ssid) [ -n "$3" ] && cfg_set ssid "$3" && echo "SSID=$3" ;;
        pass) [ ${#3} -ge 8 ] || { echo "密码至少 8 位"; exit 2; }
              cfg_set pass "$3" && echo "密码已保存" ;;
        *)    echo "用法: hotspot.sh set ssid|pass <值>" ;;
    esac ;;
rand)
    _r=$(( (RANDOM * 32768 + RANDOM) % 90000000 + 10000000 ))
    cfg_set pass "$_r"; echo "新密码: $_r" ;;
*)
    sed -n '4,20p' "$0" ;;
esac
