# AI 交接文档 — StoryCam Desktop

> 写给下一个接手的人（或 AI）。目标：读完这一份，就知道**这台机器是什么、
> 代码怎么跑、编译链怎么搭、哪些能用哪些是坑、下一步该做什么**。
>
> 最后更新：2026-11-01

---

## 0. 一句话

在 DJI Osmo Action 5 Pro（root）上，用 **kiosk 模式**把 DJI 原生界面顶掉，跑一套
**LVGL 8.3 + FreeType over Wayland** 的自绘桌面（`lvgl-ui`，712×400），外加一个
独立的专业录像 UI（`rec-cam`）。相机本体功能（8K 录制）仍可用，退出桌面即恢复原生界面。

当前状态：**桌面可日常使用**；亮度调节、蓝牙两项有硬性阻塞（见 §8）。

---

## 1. 硬件与系统环境

| 项 | 值 |
|---|---|
| 设备 | DJI Osmo Action 5 Pro |
| SoC | Qualcomm QCS8550（`kalama`） |
| 内核 | `5.15.123-ab379`（aarch64，Toybox 用户态） |
| libc | glibc 2.35 |
| 权限 | root（adb shell 直接是 root） |
| 序列号 | `123456789ABCDEF`（**现场常有第二台设备**，所有 adb 命令必须 `-s`） |
| adb | `D:\工具\platform-tools\adb.exe` |
| 桌面根目录 | `/mnt/media_rw/emulated/StoryCam`（SD 卡，exfat，**默认 noexec**） |
| 启动器目录 | `/data`（`storycam-desktop.sh`、`sdexec.sh`、`reccam-start.sh`） |

### 显示

| 项 | 值 |
|---|---|
| 主屏 | DSI-1，面板原生 **400×712**，`/etc/xdg/weston/weston.ini` 里 `transform=rotate-270` → 逻辑 **712×400** |
| 主屏面板 | `truly RM690C0 dsi0 cmd amoled`（AMOLED，纯黑像素不发光） |
| 副屏 | DSI-2，**342×342** 方形，`CH13613 dsi1 cmd amoled` |
| 背光节点 | `/sys/class/backlight/panel0-backlight`（主）/ `panel1-backlight`（副）—— **写它不生效，见 §9.1** |

### 输入

| 节点 | 设备 | 说明 |
|---|---|---|
| `/dev/input/event6` | `fts_ts_3269`，ABS 400×712 | **主屏触摸**，程序按 400×712 原生坐标读，映射 `logical_x = raw_y`，`logical_y = 399 - raw_x` |
| `/dev/input/event4` | `fts_ts`，ABS 342×342 | 副屏触摸 |
| `/dev/input/event5/7` | `fts_ts,pen` | 手写笔 |

程序对 event6 做 **EVIOCGRAB 独占**。任何其他进程（osk / wayland-seat-proxy / 另一个 lvgl-ui）抢到它，桌面就会"点什么都没反应"。

### 关键系统服务（DJI 侧）

| 服务 | 作用 |
|---|---|
| `init_display.service` | 拉起 weston（DJI 定制版，`sdm-backend.so`，**没有 wl_seat**） |
| `gui.service` | 主屏 DJI 界面（`dji_gui_on_disp0`，Embedded Wizard） |
| `sub_gui.service` | 副屏 DJI 界面 |
| `dji_camera3.service` | 相机栈根服务；停它 = DJI 界面起不来 |

---

## 2. 运行时架构

```
desktop-ui.service  (systemd)
   └─ /data/storycam-desktop.sh
        └─ /mnt/.../StoryCam/bin/desktop-ui-run.sh
             ├─ kiosk-enter.sh        # 停 DJI gui/sub_gui/dji_camera3、给 weston 打 libwfix 补丁、装字体、清残留
             └─ exec lvgl-ui          # LVGL 桌面（Wayland 客户端，wl_shell 全屏）
                  └─ 退出时 kiosk-exit.sh  # 还原 weston + 拉起 DJI 三个服务
```

- `sdexec.service`：开机把 SD 卡 `remount,exec`（exfat 默认 noexec，不 remount 就跑不了二进制）。
- `reccam.service`：独立录像 UI，`Conflicts=desktop-ui.service`，退出时同样走 `kiosk-exit.sh`。
- 桌面进程被 SIGTERM 时 `g_run=0` → 主循环退出 → `logic_restore()` → `kiosk-exit.sh`。

### 桌面 UI 内部分层

```
main.c                 入口：信号、初始化、主循环（lv_timer_handler + lvgl_port_poll + logic_poll + ui_ext_poll）
lvgl_port.c            Wayland 平台层：wl_shell 全屏 surface、wl_shm 双缓冲、EVIOCGRAB 触摸读取、BMP 快照
logic/logic.c          业务逻辑：卡片路由、WiFi 脚本、背光、电量、音量、AI、RID
logic/logic_ext.c      扩展逻辑：双屏背光、长续航、剪贴板、热点
ui/ui_home.c           首页（文字型仪表盘：左导航 + 右读数）
ui/ui_settings.c       设置 / WiFi / 密码
ui/ui_tools.c          工具（系统信息 / 任务管理 / CPU / 温度 / 充电）
ui/ui_ext.c            屏幕与背光 / 长续航 / 剪贴板 / 热点
ui/ui_gallery.c        文件管理（照片/视频）
ui/ui_more.c           更多（雷达/对话入口——**已按要求移除，页面仅剩空壳**）
ui/ui_rdp.c            远程桌面（RDP）
ui/kit/kit.{h,c}       ★ UI 库：设计令牌 + 控件（所有页面应只用它）
ui/ui_font.c           运行时 FreeType 字体：NotoSansSC-Bold/Medium、Liberation、mdi
thermal.c              温度读取
touch_state.c          evdev 触摸状态机（slot / tracking id / SYN）
```

---

## 3. 编译链

### 工具

| 项 | 值 |
|---|---|
| 交叉编译器 | **zig 0.16.0**（Windows 版，随包附带：`tools/zig-x86_64-windows-0.16.0/zig.exe`） |
| target | `aarch64-linux-gnu.2.35` |
| 优化 | `-O2 -g`（带调试符号，崩溃有 backtrace） |

### 依赖（全部随包）

| 依赖 | 位置 | 说明 |
|---|---|---|
| LVGL 8.3.11 | `vendor/lvgl/` | 构建时 `vendor/lvgl/src/**/*.c` 全量编译 |
| wayland-client | `sysroot/lib/libwayland-client.so.0.20.0` | 直接作为链接输入 |
| FreeType | `sysroot/lib/libfreetype.so.6.18.1` | 直接作为链接输入 |
| 头文件 | `sysroot/wl/usr/include`、`sysroot/freetype/usr/include/freetype2` | |

### 构建命令

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build-lvgl.ps1     # 209 个 C 文件 -> dist\lvgl-ui
powershell -ExecutionPolicy Bypass -File scripts\build-reccam.ps1   # -> dist\rec-cam
```

两个脚本都会：
- 把 zig 的全局/本地缓存指到仓库内 `.zig-cache\`（避免 %TEMP% 权限问题）
- 递归收集 `src/lvgl_ui/**/*.c`（新增文件**不需要改脚本**）
- 输出到 `dist\`，并在末尾打印 `BUILD_RC=0`

### 产物

| 文件 | 大小（约） | 说明 |
|---|---|---|
| `dist/lvgl-ui` | 3.5 MB | 桌面，aarch64 ELF，动态链接 glibc 2.35 |
| `dist/rec-cam` | 3.0 MB | 录像 UI |

验证：`file dist/lvgl-ui` 应为 `ELF 64-bit LSB executable, ARM aarch64`。

---

## 4. 部署

```powershell
powershell -ExecutionPolicy Bypass -File scripts\deploy.ps1 -Serial 123456789ABCDEF
```

`deploy.ps1` 做四件事（**这是唯一的部署入口，别手工 push**）：

1. 推二进制：`dist/lvgl-ui`、`dist/rec-cam` → `/mnt/.../StoryCam/`
2. 推启动器/脚本：`deploy/*` → `/data`、`/mnt/.../StoryCam`、`/etc/systemd/system`
3. 推设备脚本：`device/*.sh` 逐个 → `/mnt/.../StoryCam/`
4. **修 CRLF + chmod 755 + `systemctl daemon-reload`**
   （adb push 会丢执行位、Windows 换行会让 `#!/bin/sh` 失效——这一步不能省）

> ⚠️ `deploy.ps1` 含中文注释，**必须保存为 UTF-8 with BOM**，否则 PowerShell 5.1 解析报错。

### 手工兜底

```sh
mount -o remount,exec /mnt/media_rw/emulated
cd /mnt/media_rw/emulated/StoryCam && sed -i 's/\r$//' *.sh bin/*.sh && chmod 755 *.sh bin/*.sh
systemctl daemon-reload && systemctl restart desktop-ui
```

---

## 5. 已完成的功能

| 模块 | 状态 |
|---|---|
| kiosk 接管/交还（含 weston 补丁、DJI 服务恢复） | ✅ 稳定 |
| 首页（5 项导航 + 温度/主频/电量/存储读数） | ✅ |
| 设置（WiFi 扫描/连接/保存密码/忘记、亮度、音量、自动息屏） | ✅（亮度见 §8） |
| 工具（系统信息、任务管理器杀进程、CPU 调频、温度、充电） | ✅ |
| 屏幕与背光（双屏滑块/开关/立即息屏） | ✅ UI 可用，实际背光见 §8 |
| 长续航模式（降亮度/关副屏/省电调度/停后台） | ✅ |
| 无线热点（hostapd + dnsmasq，AP 模式） | ✅ 实测可起 |
| 剪贴板历史（存/列/取/清空/导出） | ✅ |
| 文件管理（相册浏览、图片/视频播放） | ✅（旧控件样式） |
| 远程桌面（RDP 客户端） | ✅（旧控件样式） |
| 独立录像 UI `rec-cam`（4K/8K、QP、曝光、ISO、锐度、对比度、抓拍） | ✅ |
| 8K 录制管线（qtiqmmfsrc sensor-mode=9 + djicamc2venc + ts→mp4 remux） | ✅ 实测 29.9fps / 117–210 Mbps |
| UI 库 `ui/kit`（9 令牌 + 控件） | ✅ 首页/设置/工具/扩展页已迁移 |

---

## 6. 源码里的关键常量

| 常量 | 值 | 位置 |
|---|---|---|
| 屏幕 | 712×400 | `kit.h` `K_W/K_H` |
| 状态栏 | 34px | `K_STATUSBAR` |
| 顶栏 | 66px | `K_HEAD_H` |
| 行高 | 56px | `K_ROW_H` |
| 强调色 | `#0A84FF`（systemBlue） | `K_ACCENT` |
| 开关"开" | `#34C759`（systemGreen） | `K_GREEN` |
| 背光节点 | `panel0-backlight` / `panel1-backlight` | `logic.c`、`screen.sh` |
| 触摸节点 | `/dev/input/event6` | `lvgl_port.c` |
| 日志 | `/mnt/.../StoryCam/desktop-ui.log` | — |

---

## 7. 调试与验收手段

```sh
# 截图（LVGL 自己渲染的帧缓冲，24bpp BMP）
kill -USR1 $(pidof lvgl-ui)          # -> /tmp/screen.bmp

# 切屏（调试用）
kill -USR2 $(pidof lvgl-ui)          # 下一屏
echo 2 > /tmp/ui-page && kill -USR2 $(pidof lvgl-ui)   # 直接跳到第 2 屏
#   0 首页 1 设置 2 工具 3 系统信息 4 任务管理 5 CPU 6 温度 7 充电
#   8 屏幕与背光 9 长续航 10 热点 11 剪贴板 12 相册 13 更多 14 对话 15 远程桌面
```

BMP → PNG（Windows 侧，用随包的 Python + Pillow）：

```powershell
& 'C:\Users\Administrator\.dsh\dsh-runtimes\dsh-primary-runtime\dependencies\python\python.exe' -c "from PIL import Image; Image.open(r'D:\tmp\screen.bmp').save(r'D:\tmp\screen.png')"
```

日志：`adb shell tail -f /mnt/media_rw/emulated/StoryCam/desktop-ui.log`
（含 `touch acquired`、`screen: off/on`、`debug: page N/15`、崩溃 backtrace）

---

## 8. 未完成 / 已知问题

### 8.1 亮度调节**没有实际效果**（最高优先级）

- `echo N > /sys/class/backlight/panel0-backlight/brightness` 会被驱动丢弃：
  `backlight command 51 msg aod_status on to return`（面板被判 AOD，DCS 0x51 不下发）。
- `display_aod_ctr`、`bl_power`、`dpms`、`fb0/blank`、重启 weston 全部无效。
- 唯一能到达面板的是 DSI 调试口：`printf '51 01 XX' > /sys/kernel/debug/dri/0/DSI-1/tx_cmd`
  —— **但 `0x00` 会把面板打进黑屏态且 0x51 拉不回来，只能整机重启**（已踩过一次）。
- 现状：`logic.c` 的 `bl_dcs()` 调用**已注释**；`screen.sh`/`power-mode.sh` 的 `dcs()` 直接 return。
- 安全的重试工具：`device/bright-dcs.sh`（硬性下限 30，拒绝发 0）。
- 详见 `docs/display-brightness.md`。

### 8.2 蓝牙不可用

- 硬件：**Broadcom BCM43752**（与 WiFi 同一颗），BT 走 `/dev/ttyHS0`，固件 `/vendor/firmware/BCM43752_*.hcd`，使能脚 `gpio382`。
- 内核：`CONFIG_BT=y`、`HCIUART_SERDEV/H4/BCM/QCA=y` 且模块已加载，但：
  - DT 里 `bt-qca-converged`、`qcom,qbt_handler` 都是 `status=disabled`（QRD 模板残留，本机不是 QCA）
  - serdev 驱动在，但 UART 下没有 `bluetooth` 子节点 → 从未 probe
  - tty 线路规程 `n_hci` 在，但 `HCIUARTSETPROTO` 对所有协议返回 `Protocol not supported`
- 用户态：`/vendor/bin`、`/vendor/lib64` 无任何 BT 协议栈。
- 结论：**不改内核/DT 无法启用**。USB 蓝牙也不行（`CONFIG_BT_HCIBTUSB is not set`）。
- 替代：USB HID 键盘/鼠标可用（`CONFIG_USB_HID=y`、`CONFIG_USB_OTG=y`、`EVDEV=y`），但 UI 还没有 keypad indev。

### 8.3 还有 3 个页面没迁到 kit

`ui_more.c`、`ui_gallery.c`、`ui_rdp.c` 仍是旧控件（方角卡片 + `>`），与新样式不统一。
`ui_more` 的雷达/对话入口已删除，页面本身基本是空壳，可以直接下线。

### 8.4 其他

- `rec-cam` 仍是旧视觉（未套 kit）。
- 副屏 342×342 目前只做了背光控制，没有独立 UI。
- 桌面启动时 WiFi 状态可能短暂显示"未连接"（15 秒后自纠正）。
- `ui_more.c` 里旧字符串仍有少量英文（该页已不在导航里）。

---

## 9. 硬坑清单（每条都踩过，改代码前先看）

### 9.1 背光 sysfs 是半残的
见 §8.1。**不要**再往 sysfs 写 0 就以为屏幕会黑；**不要**发 DCS `0x51 0x00`。

### 9.2 SD 卡是 noexec
`/mnt/media_rw/emulated` 默认 noexec：
- 二进制跑不了 → `sdexec.service` 开机 remount exec
- **`popen("路径/script.sh")` 会静默失败** → 必须 `popen("sh 路径/script.sh")`
  （WiFi 状态一直"未连接"就是这个原因，已修）

### 9.3 触摸只能有一个主人
`lvgl_port` 对 event6 做 `EVIOCGRAB`。以下进程会抢走它，导致"点什么都没反应"：
`osk`、`wayland-seat-proxy`、残留的第二个 `lvgl-ui`。
- `kiosk-enter.sh` 启动前会清这三个
- `logic_poll()` 有看门狗：无会话却处于 suspended → 每 2s 重取触摸

### 9.4 `suspended` 状态
浏览器/视频播放会 `lvgl_port_suspend()`（释放触摸与 surface），结束时 `resume()`。
若会话被外部杀掉，会一直 suspended → 界面无响应。看门狗已兜底。

### 9.5 字体
- `k_font()` = NotoSansSC-**Medium**（正文）
- `k_font_bold()` = **Bold**（标题）
- `k_meta()` = Liberation **无中文字形**，只能用于 ASCII（单位、机型名）→ 否则豆腐块
- 运行时从 SD 卡加载：`/mnt/.../StoryCam/fonts/*.otf`

### 9.6 Wayland
DJI 的 weston **没有 wl_seat**（不导出输入），且 xdg-shell 有缺陷 → 用 `wl_shell` + 自读 evdev。
`tools/xdg_shell_min.c` 是最小 xdg-shell 垫片（部分页面用）。

### 9.7 录像管线
- `qmmf-server` 是 systemd 服务，**不能 killall**，只能 `systemctl restart/stop`
- `target-bitrate` 无效；QP 范围正数 **2..37**
- 8K NV12 一帧 47.5 MB，CMA 只有 ~90 MB 空闲 → `rec-start.sh` 会等 CMA ≥ 72 MB
- 8K 实测 29.9fps、117–210 Mbps；`mpegtsmux` 的 fps 元数据不可信，用 `ffprobe -count_frames`

### 9.8 adb push
- 不保留执行位（一律 0644）→ 必须 chmod
- 路径不要用 MSYS 风格（`/d/...`）；Windows 侧用 `D:/...`
- 多设备时必须 `-s`

### 9.9 页面切换禁止用 lv_scr_load_anim（会崩）
LVGL 8.3 的 `lv_scr_load_anim` 带 240ms 动画时，上一次加载动画没跑完又叠一次
（手指快速"工具→系统信息"就能复现），内部 prev_scr/scr_to_load 状态打架，
`lv_obj_set_pos` 解引用野指针 → **段错误崩溃重启**。
**全工程页面切换一律 `lv_scr_load()`（瞬时）**——已验证 120ms 间隔连切 48 次无崩溃。
瞬时加载同时消灭了 240ms 的滑动等待，页面秒开。

---

## 10. 接手建议（第一小时）

1. `adb devices`，确认只有/选中 `123456789ABCDEF`
2. `systemctl status desktop-ui`，看日志尾部有没有 `touch acquired`
3. `powershell -File scripts\build-lvgl.ps1` 确认能过（`BUILD_RC=0`）
4. `kill -USR1 $(pidof lvgl-ui)`，pull `/tmp/screen.bmp` 看当前界面
5. 想改 UI：只改 `ui/kit/` 里的令牌与控件，不要在页面里写死颜色/间距
6. 想加页面：在 `ui/` 下新建文件（构建脚本自动收集），用 `k_screen()` 起骨架
7. 动亮度前先读 `docs/display-brightness.md`——那里有一次黑屏事故的完整记录

---

## 11. 变更记录（最近一轮）

- **修复快速切页必崩**（segfault → 桌面重启循环，体感就是"卡死"）：
  全工程 `lv_scr_load_anim(240ms)` → `lv_scr_load()` 瞬时加载，见 §9.9；
  移除设置页逐控件淡入 stagger（每帧全屏透明度混合掉帧）
- **FreeType 缓存重配**：`lv_freetype_init(0, 0, 4MB)`（faces/sizes 不再设限，
  原来 8 面/24 槽对 5 字面×二十字号疯狂驱逐重开）+ `LV_FREETYPE_SBIT_CACHE 1`
  （缓存光栅化位图而非矢量轮廓，同负载 CPU 25%→18%）
- FPS 排查结论：面板 60Hz、LVGL 渲染 62fps@25%CPU 都够 —— 之前的"卡"
  主体是崩溃重启循环 + 动画排队，不是渲染力不足
- **纵向居中全面改为按真实字体行盒计算**（kit.c 的 `lh()/vcenter()/two_line_y()`）：
  FreeType 中文字体行盒 ≈ 字号 ×1.4~1.5，之前写死的 y 是拿字号当文字高度拍的，
  造成标题顶线、箭头悬空、单位错位。涉及 k_screen/k_statusbar/k_nav_row/
  k_list_row/k_switch_row/k_slider_row/k_state 全部控件
- 新增 `k_val_unit()`：大数字+单位 flex 行，单位自动贴数字右侧并垂直居中
  （首页 °C/%、k_readout 都走它），不再手摆 x 偏移
- 新增 `k_val_unit` 后设置页数值列右对齐（亮度/音量/自动息屏同一列）；
  设置页顶栏、开关行同样按行盒居中
- 背光页内容整体下移留白、脚注行距统一；相册页 header 换 `k_screen`，
  路径/曲名移到 header 右侧（原来叠在标题下被分隔线裁切）
- 对比度：K_LINE2 0x141414→0x2C2C2E（行分隔线在纯黑上可见）、
  K_FAINT 0x5A5A5E→0x707074（暗字可读）
- UI 库 `ui/kit` 建立；首页/设置/工具/扩展页迁移
- 配色改为 iOS 系统色（systemBlue/Green/Yellow/Red + label 层级 + separator）
- 圆角：按钮 8 / toast 12 / 开关胶囊 / 滑杆圆钮；列表行保持通栏
- 导航改为 5 项：回到相机 / 设置 / Chromium / 文件管理 / 更多
- 去掉全部副标题；顶栏 33px 大标题 + 蓝色 `‹ 返回`
- 修复：WiFi 状态（noexec → `sh` 调用）、音量显示、滑杆 2px 命中区、副屏开关状态同步
- 移除：雷达（RID）、模型对话入口、frpc 内网穿透
