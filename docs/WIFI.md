# 无线网络（WiFi）功能

桌面「设置 → 无线网络」里的扫描 / 连接 / 断开，后端是四个 shell 脚本 +
`wpa_supplicant` + `udhcpc`，C 侧只做异步轮询（不阻塞 UI）。

## 1. 脚本（`device/`）

| 脚本 | 用法 | 输出文件 | 说明 |
| --- | --- | --- | --- |
| `wifi-scan.sh` | 无参 | `/tmp/wifi-scan.out` | `ip link set wlan0 up` + `iw dev wlan0 scan`，解析后按信号排序，每行 `SSID\|dBm\|加密(WPA2/WPA/OPEN)`，首行 `OK n` 或 `FAIL` |
| `wifi-connect.sh` | `SSID [密码]` | `/tmp/wifi-conn.out` | 起 `wpa_supplicant`，等 `wpa_state=COMPLETED`，再 `udhcpc` 取 IP；结果 `OK <ip>` / `FAIL <原因>` |
| `wifi-status.sh` | 无参 | stdout 一行 | `UP <ssid> <ip> <dbm>` 或 `DOWN` |
| `wifi-off.sh` | 无参 | — | 杀 `wpa_supplicant`/`udhcpc`、`wlan0 down` |

生成 wpa 配置时会写 `ctrl_interface=/var/run/wpa_supplicant`（否则 `wpa_cli` 连不上），
密码用 `wpa_passphrase` 生成 PSK（**密码 < 8 位会被拒绝** → `FAIL psk`）。

## 2. C 侧集成（`src/lvgl_ui/logic/logic.c`，UI 在 `src/lvgl_ui/ui/ui_settings.c`）

- **逻辑层**跑脚本：`logic_wifi_scan()` / `logic_wifi_connect(ssid, psk)` /
  `logic_wifi_off()` 用 `fork()+execl()` 起脚本（异步、不阻塞 UI），子进程由
  `logic_poll()` 的 `waitpid(-1, WNOHANG)` 统一回收。
- **状态机**：`WIFI_IDLE → WIFI_SCANNING / WIFI_CONNECTING → WIFI_IDLE`；
  `logic_poll()` 每轮读 `/tmp/wifi-scan.out`、`/tmp/wifi-conn.out` 的首行
  （`OK …` / `FAIL …`），扫描 35 s、连接 50 s 超时。状态变化时 `logic_wifi_version()`
  自增，完成提示通过 `logic_take_event()` 交给 UI。
- `wifi-status.sh` 走 `popen()` 同步读一行（约 100 ms），**只在进入设置/无线网络页和
  动作完成后调**，不做周期轮询，避免阻塞主循环。
- **UI 层**（`ui_settings.c`）：无线网络页 = 状态行 + 「扫描」/「断开」+ 可滚动网络列表
  （最多同时显示 8 行，逻辑层保留 16 条）；点某行 → 密码页（`lv_keyboard`）。
  300 ms 的 `lv_timer` 负责把完成提示显示为 toast 并刷新列表。
- 连接前 UI 校验：OPEN 网络可留空密码；WPA/WPA2 要求 ≥8 位。
- 页面文案：状态行 `已连接 <ssid> <ip> <dbm>` / `未连接`；
  toast：`扫描中...`/`扫描完成：N 个网络`/`已连接！`/`失败：…`。

## 3. 手工命令（调试用）

```sh
# 扫描
/blackbox/ai/wifi-scan.sh ; cat /tmp/wifi-scan.out
# 连接（开放网络）
/blackbox/ai/wifi-connect.sh milktea ; cat /tmp/wifi-conn.out
# 连接（WPA2）
/blackbox/ai/wifi-connect.sh MySSID 'mypassword' ; cat /tmp/wifi-conn.out
# 状态
/blackbox/ai/wifi-status.sh
# 断开
/blackbox/ai/wifi-off.sh
# 直接查
/usr/sbin/wpa_cli -i wlan0 status
ip -4 addr show wlan0
iw dev wlan0 link
```

## 4. 注意事项 / 坑

- **DJI 会抢网卡**：`dji_network.service` / `wlan_daemon.service` 管理 AP 模式，连 STA 前脚本会
  `pkill wpa_supplicant/hostapd/udhcpc`；必要时先停相关服务。
- **wpa 配置必须含 `ctrl_interface`**，否则 `wpa_cli` 报 `non-global ctrl_ifname`。
- **关联卡 SCANNING**：曾因扫描解析把 WPA2 误判为 OPEN（走 `key_mgmt=NONE`）导致连不上；
  已修正扫描脚本按同 SSID 取最高安全级别。
- **中文 SSID 被转义**：`iw scan` 把非 ASCII 字节打成 `\xNN`（实测 `茶室_5G` →
  `\xe8\x8c\xb6...`），既显示成乱码串、也会让 `wifi-connect.sh` 写进 wpa 配置后连不上。
  已修正 `wifi-scan.sh`：解析时解回真实字节，结果文件按 UTF-8 二进制写出。
- **拒绝 NULL/wrong**：`wpa_passphrase` 对 <8 位密码直接失败。
- 无 NetworkManager；DNS 靠 `udhcpc` 写入 `/etc/resolv.conf`（覆盖层）。
- 已实测可连（用户确认）；连上后浏览器可访问真实站点。
