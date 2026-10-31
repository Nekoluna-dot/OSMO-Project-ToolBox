> **共享设备知识**（三个项目各留一份副本）：记录的是 DJI Osmo Action 5 Pro 这台设备的
> 实测结论。部分文件路径为历史时期写法（如 `/blackbox/ai`），以当前项目 README 为准。

# 相机概况（DJI Osmo Action 5 Pro）

> 全部为实测事实。命令在设备端（`adb shell`）执行。

## 1. 硬件与系统

| 项 | 值 | 获取方式 |
| --- | --- | --- |
| 机型 | DJI Osmo Action 5 Pro | — |
| 系统产品名 | `qcs8550_ac204` | `getprop ro.product.name` |
| SoC | Qualcomm **QCS8550** | — |
| 内核 | Linux 5.15.123 aarch64 | `dmesg` |
| CPU | 8 核 | `grep -c ^processor /proc/cpuinfo` |
| 内存 | 总 ~2868 MB，日常可用偏低（~100–300 MB 空闲）；swap ~1.36 GB | `free -m` |
| glibc | **2.35** | `ldd --version` |
| root | 有 | `id` |
| SELinux | **Permissive**（`getenforce`） | |
| init | systemd（PID 1） | |
| journald | **不可用**（`No journal files were found`） | 只能看 `logcat` / 设备内文件日志 |
| ADB | 可用（USB） | `adb devices` |
| DNS/网络 | 依赖 WiFi；无网时 wlan0 可能 DOWN | |

## 2. 显示与合成

| 项 | 值 |
| --- | --- |
| 合成器 | **weston 10.0.2（DJI 定制）**，后端 `sdm-backend.so`（Qualcomm 私有） |
| 渲染 | **`--use-pixman` 软件合成**（命令行参数） |
| Wayland socket | `/run/user/root/wayland-1`（`XDG_RUNTIME_DIR=/run/user/root`） |
| 全局接口 | `wl_compositor` / `wl_shm` / `wl_shell` / `wl_output` / `xdg_wm_base` / `wp_viewporter` / `zxdg_output_manager_v1` / `screen_capture` / `weston_qti_extn` / `weston_desktop_shell` … |
| **无 `wl_seat`** | registry 里没有 → 客户端拿不到 Wayland 输入（我们自己读 `/dev/input`） |
| 后屏（触摸主屏） | **712 × 400** |
| 副屏 | 由 `sub_gui` 驱动（front-display） |

启动：`init_display.service` → `/etc/initscripts/init_qti_display start`，运行
`weston --debug --use-pixman --idle-time=0 --log=/tmp/logcat.weston.log --config=/etc/xdg/weston/weston.ini`。
weston.ini 里两个 output（`DSI-1-61` rotate-270、`DP-1`）。

### ⚠️ DJI 改过的 `xdg_toplevel` 协议
weston 的 `xdg_toplevel` 在 **opcode 6** 插入非标准请求 `set_position(uu)`，使 opcode≥6 相对
标准 xdg-shell **整体错位一格**（详见 `docs/ARCHITECTURE.md` 与 `BROWSER.md`）。这是浏览器线的核心障碍。

## 3. 输入设备

| 设备 | 名称 | 说明 |
| --- | --- | --- |
| `/dev/input/event6`（编号非稳定） | **`fts_ts_3269`** | 触摸屏 |
| event0 | `gpio-keys` | 按键 |
| event1 | `qcom-hv-haptics` | 振动 |
| event2 | `pmic_resin` | |
| event4/5/7 | `fts_ts` / `fts_ts,pen` | 笔 |
| event8/9 | 动态出现 | |

触摸**原始量程 `ABS_MT_POSITION_X` 0..400、`Y` 0..712**（竖装），映射到逻辑 712×400：

```
x = raw_y               # raw_y ∈ [0,712] → x ∈ [0,712]
y = 399 - raw_x         # raw_x ∈ [0,400] → y ∈ [0,400]
```

代码里**按名字遍历 `event0..31` 找 `fts_ts_3269`**，不要写死编号。

## 4. 分区布局

| 挂载点 | 设备 | fs | 容量/空闲 | 说明 |
| --- | --- | --- | --- | --- |
| `/` | sda8 | ext4 | 1.6 G / ~118 M | 系统，只读为主 |
| `/blackbox` | sda11 | ext4 | 3.5 G | 部署目录 `/blackbox/ai/`；**满盘(≈98%)会被 DJI 守护 `rm -rf /blackbox/ai`** |
| `/blackbox/upgrade` | sda12 | ext4 (rw,可执行) | 2.6 G | **放大件（chrome 本体）**，避开清理 |
| `/mnt/media_rw/emulated` | sda13 | exfat (**noexec**) | 48 G | SD 卡；可读写但**不能执行** |
| `/tmp` | tmpfs | — | ~1.3 G | 重启即失；字体/运行配置/输出 |
| `/data`, `/cache`, `/etc`, `/var/*` | overlay | — | ~71 M | 可写覆盖层 |
| `/persist` `/factory_data` `/firmware` … | 小分区 | — | — | 不动 |

> **磁盘守护**：`dmesg` 里能看到 `T2055` 进程周期性统计各 path 大小（`INFO/WARNING path: /blackbox/... size`），
> 磁盘满时会执行 `clear blackbox by cmd: rm -rf /blackbox/ai`。**保持 `/blackbox` 有余量**。

## 5. 关键 systemd 服务

| 服务 | 进程 | 作用 | 备注 |
| --- | --- | --- | --- |
| `gui.service` | `dji_gui_on_disp0` | 后屏原生 UI（rear-display） | `Restart=always`；用私有 `set_position` |
| `sub_gui.service` | `dji_gui_on_disp1` | 副屏 UI（front-display） | `Restart=always` |
| `dji_camera3.service` | `dji_camera3 -g -u -T` | 相机 | `Restart=always`；`Requires=qmmf-server` |
| `qmmf-server.service` | `qmmf-server` | Qualcomm 媒体框架 | 常驻，CPU 占用较高 |
| `init_display.service` | `init_qti_display` | 起 weston | `RemainAfterExit=yes` |
| `servicemanager.service` | `servicemanager` | DJI 服务管理 | `Restart=always` |
| `leprop.service` | — | 属性服务 | |
| 其它 | dji_sys / dji_network / dji_media / dji_ftpd / wlan_daemon … | | 116 个 unit |

> 停 DJI GUI 三服务做独占时，务必 `systemctl --runtime mask --now`（否则 `Restart=always` 会拉起，
> 在补丁版 weston 下会反复断连风暴）。详见 `docs/ARCHITECTURE.md`。

## 6. WiFi / 系统自带工具

- 无线：`iw` / `wpa_supplicant` / `wpa_cli` / `wpa_passphrase` / `udhcpc`（无 NetworkManager）。
- 网卡 `wlan0`，DJI 有 `wlan_daemon`/`dji_network` 会管理 AP 模式；做 STA 时需注意抢占。
- 扫描：`iw dev wlan0 scan`；连接脚本见 `docs/WIFI.md`。

## 7. 逆向/分析类工具（设备端）

`readelf`、`strings`、`strace`（无 `gdb`/`objdump`/`uprobe`）。`/usr/bin/weston-screenshooter` 可截合成器输出。
