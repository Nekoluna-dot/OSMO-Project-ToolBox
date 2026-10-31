> ⚠️ **文档已过时**：本文描述的是旧版卡片式 UI。当前实现见 `AI-HANDOVER.md` 与 `ui-kit.md`。

> **共享设备知识**（三个项目各留一份副本）：记录的是 DJI Osmo Action 5 Pro 这台设备的
> 实测结论。部分文件路径为历史时期写法（如 `/blackbox/ai`），以当前项目 README 为准。

# 架构总览

本项目在**不改固件**的前提下，给相机叠加了：自定义桌面 → WiFi 设置 → 浏览器 Kiosk。
全部以独立 Wayland 客户端 + systemd 服务运行，与原厂 weston/DJI 服务共存或互斥。

## 1. 运行态分层

```
┌────────────────────────────────────────────────────────────────────┐
│ 桌面 UI  desktop-ui (C, xdg_shell + Cairo + wl_shm)                 │
│   · 五卡片：相机 / 设置 / 浏览器 / 相册 / 工具 + 退出               │
│   · EVIOCGRAB 独占 /dev/input/event6 触摸；跟手指示圈               │
│   · 点「浏览器」fork/exec browser-session.sh，释放触摸独占          │
│   · 点「相机」退出 → kiosk-exit.sh 恢复原厂 weston + DJI            │
└───────────┬───────────────────────────────────────┬────────────────┘
            │ 选项：设置/WiFi                          │ 选项：浏览器
            ▼                                         ▼
┌───────────────────────────┐        ┌────────────────────────────────┐
│ Settings/WiFi (同进程屏)  │        │ browser-session.sh             │
│  scan/connect/off 脚本    │        │  ├ chrome-kiosk.sh → Chrome    │
│  wpa_supplicant+udhcpc    │        │  │   (--kiosk, --ozone=wayland)│
└───────────────────────────┘        │  └ kiosk-bridge.py (CDP 桥)    │
                                     │      · 读触摸→CDP 触摸          │
                                     │      · 注入 overlay(地址栏+键盘)│
                                     │      · 多标签：每个 page target │
                                     │      · 按键队列→Input.insertText│
                                     └────────────────────────────────┘
            │                                         │
            ▼                                         ▼
┌────────────────────────────────────────────────────────────────────┐
│ weston 10.0.2 (DJI 定制, --use-pixman)   socket /run/user/root/wayland-1│
│  · kiosk 模式下带 libwfix 补丁（修 xdg_toplevel opcode 错位 + 可空 seat）│
└───────────┬────────────────────────────────────────────────────────┘
            ▼
        后屏 712×400
```

## 2. 两种 weston：原厂 vs 补丁版（互斥）

| | 原厂 weston | 补丁版 weston |
| --- | --- | --- |
| 启动 | `systemctl restart init_display.service`（无 preload） | 同，但在 `/run/systemd/system/init_display.service.d/wfix.conf` 注入 `Environment=LD_PRELOAD=/blackbox/ai/libwfix.so` |
| 用途 | 运行 DJI 原生 UI（gui/sub_gui/dji_camera3） | 运行 Chrome（标准 xdg-shell 客户端） |
| 适用 | 非 kiosk 状态 | 桌面/浏览器 Kiosk 状态 |

**为什么必须互斥**：`libwfix` 会删掉 DJI 私有的 `set_position`。DJI GUI 客户端依赖它，
若同时运行会被 weston 断开并触发 `Restart=always` 反复重启 → 断连风暴 → CPU 打满。

### 切换脚本

- `kiosk-enter.sh`（桌面启动时）：
  1. `systemctl --runtime mask --now gui/service sub_gui/dji_camera3`（停且阻止自启）
  2. 写 `/run/systemd/system/init_display.service.d/wfix.conf`（运行时 drop-in，重启即失，安全）
  3. `systemctl restart init_display.service` → **补丁 weston 由 systemd 托管**（放回 init_display 的持久 cgroup）
  4. 拷贝 `fonts/*.ttf` → `/tmp/.fonts` + `fc-cache`
  5. 清掉残留的浏览器会话
- `kiosk-exit.sh`（桌面退出时后台拉起）：
  1. 删 drop-in、`systemctl restart init_display`（原厂 weston）
  2. `--runtime unmask` + start DJI 三服务
  3. 清掉残留浏览器会话

> `desktop-ui.service` 必须 `KillMode=process`，否则桌面进程退出时，systemd 会把它同 cgroup
> 拉起的 `kiosk-exit.sh` 一起杀掉 → 只杀了 weston 没起回原厂 → 黑屏。

## 3. weston 补丁 `libwfix.c`（LD_PRELOAD）

**问题**：DJI 的 `xdg_toplevel` 方法表在 opcode 6 多了 `set_position(uu)`，标准 Chrome 的
`set_max_size`(op7) 被 weston 当 `resize`(op7) 解 → `message too short` → 断连。
另外本合成器无 `wl_seat`，而 weston 拒绝 `move/resize/show_window_menu` 的 NULL seat。

**做法**：`libwfix.c` 在 weston 启动时（`libweston-desktop` 是 dlopen，用后台线程延迟重试）：
1. 定位内存里 `xdg_toplevel` 的 `wl_interface`；
2. 从 **`wl_interface.methods`（解包表）** 和 **`wl_resource_set_implementation` 传入的实现表**中
   **同步前移一格**，删除 `set_position`（拦截该调用拿到实现表）；
3. 把 `move/resize/show_window_menu` 的签名字符串前缀加 `?`（可空 seat）。

日志：`/tmp/wfix.log`。原厂 weston 二进制**不做任何修改**（纯运行时内存补丁）。

## 4. 触摸输入路径

- **桌面**：`desktop-ui` 自己 `EVIOCGRAB` 独占 `/dev/input/event6`，直接读，不走 Wayland 协议。
- **浏览器**：桌面进入会话时**释放独占**（`EVIOCGRAB 0`）；`kiosk-bridge.py` 读同一设备，
  换算坐标后经 CDP `Input.dispatchTouchEvent` 发给 Chrome（并发给当前**可见**标签）。
- 退出浏览器后桌面重新 `EVIOCGRAB 1`。

## 5. 字体

- 中文 UI 字体 **汉仪文黑（family `HYWenHei`）**：`assets/fonts/hk4e-zh.ttf`。
- 设备端：`/blackbox/ai/fonts/`（持久）→ 启动拷到 `/tmp/.fonts`（`/usr/share/fonts` 只读）+ `fc-cache`。
- desktop-ui 用 cairo `cairo_select_font_face("HYWenHei")`，启动器设 `HOME=/tmp`；
  浏览器 overlay CSS `font-family:"HYWenHei",sans-serif`。

## 6. 渲染路径（当前全 CPU）

| 层 | 方式 |
| --- | --- |
| Chrome | Skia 软件光栅 + 软件合成（`--disable-gpu --in-process-gpu`） |
| weston | pixman 软件合成 |
| desktop-ui | Cairo 软件绘制 → `wl_shm` 共享内存 |

GPU（Adreno/msm_drm）存在但未启用；启用需解决 Chrome GPU 进程启动失败 + weston 换 GL，见 `docs/PITFALLS.md`。
