#!/bin/sh
# sysinfo.sh — dump OS / hardware facts for the desktop's 系统信息 page.
# Output format:  "#section" headers and "key|value" rows.
# Everything is read from /proc, /sys, /factory_data and a couple of helpers;
# nothing is written to the device.
line() { [ -n "$2" ] && echo "$1|$2"; }
rd()   { cat "$1" 2>/dev/null; }
aw()   { awk "$@" 2>/dev/null; }

# ------------------------------------------------------------------ 系统
echo "#系统"
NAME=""; VERSION_ID=""
[ -r /etc/os-release ] && . /etc/os-release 2>/dev/null
line "发行版" "$(echo "$NAME" | cut -d' ' -f1-4)"
line "构建"   "$VERSION_ID"
line "内核"   "$(uname -r)"
line "内核时间" "$(uname -v | cut -c1-31)"
line "主机名" "$(uname -n)"
line "架构"   "$(uname -m)"
line "init"   "$(systemctl --version 2>/dev/null | head -1 | cut -d' ' -f1-2)"
line "运行时间" "$(aw '{printf "%dh %02dm", $1/3600, ($1%3600)/60}' /proc/uptime)"
line "负载"   "$(cut -d' ' -f1-3 /proc/loadavg)"
line "进程数" "$(ls /proc | grep -c '^[0-9]')"

# ------------------------------------------------------------------ 处理器
echo "#处理器"
freq() { aw -v f="$(rd /sys/devices/system/cpu/cpu$1/cpufreq/cpuinfo_max_freq)" \
             'BEGIN{ if (f > 0) printf "%d MHz", f/1000 }'; }
line "SoC"    "QCS8550 · Snapdragon 8 Gen 2"
line "平台"   "$(rd /sys/devices/soc0/machine)"
line "芯片"   "$(rd /sys/devices/soc0/chip_id)"
line "SKU"    "$(rd /sys/devices/soc0/sku)"
line "芯片修订" "$(rd /sys/devices/soc0/revision)"
line "核心数" "$(grep -c processor /proc/cpuinfo) 核 · 在线 $(rd /sys/devices/system/cpu/online)"
line "小核 A510" "3 核 · $(freq 0)"
line "中核 A710" "4 核 · $(freq 3)"
line "大核 X3"   "1 核 · $(freq 7)"

# ------------------------------------------------------------------ 内存
echo "#内存"
line "总内存" "$(aw '/MemTotal/{printf "%.2f GB", $2/1048576}' /proc/meminfo)"
line "可用"   "$(aw '/MemAvailable/{printf "%.2f GB", $2/1048576}' /proc/meminfo)"
line "已用"   "$(aw '/MemTotal/{t=$2} /MemAvailable/{a=$2} END{printf "%.2f GB (%.0f%%)", (t-a)/1048576, (t-a)*100/t}' /proc/meminfo)"
line "Swap"   "$(aw '/SwapTotal/{printf "%.2f GB", $2/1048576}' /proc/meminfo)"

# ------------------------------------------------------------------ 存储
echo "#存储"
line "UFS 型号" "$(rd /sys/block/sda/device/model)"
line "UFS 容量" "$(aw '{printf "%.1f GB", $1/2/1048576}' /sys/block/sda/size)"
dfrow() { df -h "$1" 2>/dev/null | aw 'NR==2{printf "%s 已用 %s (%s)", $2, $3, $5}'; }
line "系统分区 /" "$(dfrow /)"
line "数据区 (SD)" "$(dfrow /mnt/media_rw/emulated)"
line "外置卡"     "$(dfrow /mnt/media_rw/sd)"

# ------------------------------------------------------------------ 显示
echo "#显示"
line "面板" "$(tr ' ' '\n' < /proc/cmdline | grep '^msm_drm.dsi_display0=' | \
              cut -d= -f2 | cut -d: -f1 | sed 's/^qcom,mdss_dsi_//; s/_/ /g')"
line "分辨率" "712 × 400"
line "背光"   "$(rd /sys/class/backlight/panel0-backlight/brightness) / $(rd /sys/class/backlight/panel0-backlight/max_brightness)"

# ------------------------------------------------------------------ 电池
echo "#电池"
B=/sys/class/power_supply/battery
line "电量" "$(rd $B/capacity)% · $(rd $B/status)"
line "电压" "$(aw -v v="$(rd $B/voltage_now)" 'BEGIN{ if (v) printf "%.3f V", v/1000000 }')"
line "电流" "$(aw -v v="$(rd $B/current_now)" 'BEGIN{ if (v) printf "%.0f mA", v/1000 }')"
line "温度" "$(aw -v v="$(rd $B/temp)" 'BEGIN{ if (v) printf "%.1f °C", v/10 }')"
line "电池" "$(rd $B/technology) · $(rd $B/health)"

# ------------------------------------------------------------------ 网络
echo "#网络"
line "wlan0 MAC" "$(rd /sys/class/net/wlan0/address)"
line "IP 地址" "$(ip -4 addr show wlan0 2>/dev/null | aw '/inet /{print $2}')"
line "WiFi" "$(iw dev wlan0 info 2>/dev/null | aw '/ssid/{s=$2} /channel/{c=$2} END{ if (s) printf "%s · ch%s", s, c }')"
line "接口状态" "$(rd /sys/class/net/wlan0/operstate)"

# ------------------------------------------------------------------ 身份
echo "#身份"
line "整机 SN" "$(rd /factory_data/device_id.txt)"
line "主板 SN" "$(rd /factory_data/board_id.txt)"
line "相机模组" "$(ls /factory_data/camera/ 2>/dev/null | grep '\.bin$' | head -1 | sed 's/\.bin$//; s/_qsc$//')"
line "adb 序列号" "$(tr ' ' '\n' < /proc/cmdline | grep '^androidboot.serialno=' | cut -d= -f2)"
line "产线标志" "$(rd /factory_data/Flag.txt)"
echo "#end"
