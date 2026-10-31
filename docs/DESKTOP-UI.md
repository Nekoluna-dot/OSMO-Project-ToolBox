> ⚠️ **文档已过时**：本文描述的是旧版卡片式 UI。当前实现见 `AI-HANDOVER.md` 与 `ui-kit.md`。

# 桌面 UI

> **当前部署的是 LVGL 版（`src/lvgl_ui/` → `dist/lvgl-ui`）**，本文第 1–7 节描述它。
> 第一代 Cairo 桌面（`src/desktop_ui.c`）是设计参照与回退选项，仍可独立构建
> （`build/build-desktop-local.bat`），见第 8 节。

## 0. 分层

```
src/lvgl_ui/
├─ main.c            入口：信号 → lvgl_port → 字体 → logic → UI → 主循环
├─ lvgl_port.{c,h}   平台层：Wayland(xdg_shell/wl_shm) + evdev 触摸 + tick，无业务
├─ touch_state.{c,h} 触摸采样队列（slot0、SYN_DROPPED、坐标换算）
├─ ui/
│   ├─ ui_home.c     首页（启动器式大圆形图标 + 状态行 + 退出）
│   ├─ ui_settings.c 设置页 / 无线网络页 / 密码页
│   ├─ ui_sysinfo.c  系统信息页（工具入口）
│   └─ ui_font.c     FreeType 中文字体（带 Montserrat 回退）
└─ logic/
    └─ logic.c       逻辑层：卡片动作、WiFi 后端、背光（不碰 LVGL 控件）
```

约定：**UI 只画控件**，一切设备动作调 `logic_*()`；**logic 不碰控件**，状态变化通过
`logic_wifi_version()` / `logic_take_event()` 回传给 UI。

## 0. 视觉与动效（2026-10 改版）

首页与设置页重做成一套 "field monitor" 语言：近黑渐变底 + 单一薄荷绿强调色，
Inter 数字 + HK WenHei 中文 + Material Design Icons 线性图标，卡片式分组。

- **布局**：左侧 344×236 的相机 hero（返回原生取景），右侧 3+2 卡片场
  （设置 / 浏览器 / 相册 / 工具 / 更多），底部一行 CPU/亮度/GPU 状态。
- **字体**：新增 `Inter.ttf`（SIL OFL）与 `mdi.ttf`（Apache 2.0，MDI webfont），
  运行时经 FreeType 加载；`ui_font_latin()` / `ui_font_icon()` 分别取用，
  中文仍走 `ui_font()`（HK WenHei + Montserrat 回退）。
- **动效**（全部只碰 opacity / translate / transform_zoom / border_opa）：
  入场 hero 上浮 + 卡片 45 ms 阶梯淡入；按下 96% 缩放 + 薄荷描边，松开回弹
  （`lv_anim_path_overshoot`）；记录键外圈呼吸；toast 顶部滑入回弹；
  设置页整页子项 18 ms 阶梯淡入。
- **空闲策略**：这块屏每次 present 都会 `memcpy` 整帧，持续动画在空闲时纯烧 CPU。
  首页呼吸动画只在开机前 10 s 与触摸后 10 s 内运行，之后冻结为静态圆环
  （实测 idle 4.8% CPU，动画期间约 11%）。
- **调试**：`kill -USR1 $(pidof lvgl-ui)` 抓帧到 `/tmp/screen.bmp`；
  `kill -USR2` 在首页/设置页之间切换，便于 adb 截图对比。

| 改版前 | 改版后（首页） | 改版后（设置） |
|---|---|---|
| ![](ui/home-before.png) | ![](ui/home.png) | ![](ui/settings.png) |

## 1. 窗口/绘制要点

- 窗口：`xdg_shell`（`tools/xdg_shell_min.c` 手写最小绑定），全屏 712×400。
- 缓冲：三缓冲，`memfd_create` + `wl_shm`；LVGL 渲染到私有内存，`present()` 时
  `memcpy` 进空闲 buffer（**绝不直接写 weston 持有的 buffer**），全屏 `full_refresh`。
- 字体：`ui_font(px)` 运行时用 FreeType 打开设备上的 TTF（`$SC/fonts/hk4e-zh.ttf`），
  按字号缓存；缺字（如 LVGL 的 `LV_SYMBOL_*`）回退到内置 Montserrat 14，
  否则会画成占位方框。`ui_font_latin()` / `ui_font_icon()` 用 `Inter.ttf` /
  `mdi.ttf`，同样按 (face, px) 缓存；FreeType 缓存 512 KB。
- 触摸：按名字 `fts_ts_3269` 遍历 `event0..63`，`EVIOCGRAB` 独占；
  坐标换算 `x=raw_y`，`y=399-raw_x`（`touch_state.c`）。
- 所有屏幕共用一个 toast：toast 挂在 `lv_layer_top()` 上，切屏后仍可见。

## 2. 屏幕结构

```
SCR_HOME ──设置卡──▶ SCR_SETTINGS ──无线网络行──▶ SCR_WIFI ──网络行──▶ SCR_PW
   ▲                     │                          │                    │
   └────── 返回 ◀────────┘◀──────── 返回 ───────────┘◀───── 返回/取消 ────┘
```

- 首页 `ui_home.c`：hero（相机）+ 五张卡（设置/浏览器/相册/工具/更多），3+2 网格。
- 设置/无线网络/密码页是独立 screen（`lv_obj_create(NULL)`），用 `lv_scr_load()` 切换；
  首页 screen 始终保留，返回即 `lv_scr_load(ui_home_screen())`。

## 3. 设置页（`SCR_SETTINGS`）

三行（宽 672，高 76）：

| 行 | 内容 | 行为 |
| --- | --- | --- |
| 无线网络 | 右侧显示 `已连接 <ssid> <ip> <dbm>` / `未连接` | 进入无线网络页 |
| 屏幕亮度 | 滑块（8..`max_brightness`）+ 百分比 | 拖动实时生效，松手写配置文件 |
| 关于 | `v0.4 · kiosk 模式` | toast 提示 |

进入设置页时同步一次 WiFi 状态（`logic_wifi_status_refresh()`，`wifi-status.sh` 的
popen 是阻塞的，只在进页面时调，不做周期轮询）。

## 4. 无线网络页（`SCR_WIFI`）

- 顶栏：`< 返回` + 标题 + 状态行；按钮「扫描」「断开」；连接中时显示「连接中...」。
- 列表：滚动容器，**最多同时显示 8 行**（`logic` 保留 16 条，按信号排序，可上下滑动）。
  每行 `SSID` + `dBm` + 加密类型（WPA2/WPA/OPEN）。
- 点网络行 → 密码页；密码页用 `lv_keyboard`（自带 大小写/符号/退格/OK），
  另有独立「连接」按钮。开放网络可留空，WPA/WPA2 要求 ≥8 位（否则 toast 拦下）。
- 扫描/连接都是**异步**：脚本写结果文件，`logic_poll()` 每轮检查
  `/tmp/wifi-scan.out`、`/tmp/wifi-conn.out`（超时 35 s / 50 s），完成后
  `logic_take_event()` 把提示交给 UI 的 300 ms `lv_timer` 显示 toast。

## 5. 屏幕亮度

- 直写 `/sys/class/backlight/panel0-backlight/brightness`（节点不存在时退化为
  扫描 `/sys/class/backlight/*/brightness` 取第一个可写项，`max_brightness` 一并读取）。
- **下限 8**：不写 0，避免把屏写黑后无法操作。
- 持久化到 `$SC/desktop-settings.cfg`（`brightness=<值>`，key=value，启动加载）。
- kiosk 期间 DJI 的电源管理被 mask，**背光由桌面接管**；点「相机」卡退出时
  `logic_restore()` 把启动时读到的原值写回（原值 <8 时回 140，给原厂 UI 一个可见初值）。
- **实测坑**：kiosk-enter 重启 weston 时，面板初始化会把背光写成它自己的默认值
  （实测 128），且时机与我们的写入**有竞争**（有时在前、有时在后）。因此启动后
  15 s 内每 500 ms 校验一次，发现被改回就重新写用户值（`bl_settle()`），
  之后不再轮询。

## 6. 触摸 / 防御性设计

- 启动时排空残留触摸事件（`lvgl_port_init` 后 `grab_touch` 会 `touch_state_reset`）。
- `SYN_DROPPED` 与队列溢出：重置 LVGL 手势，不产生误点击。
- 浏览器会话期间 `lvgl_port_suspend()` 释放触摸独占并 unmap surface，子进程退出后
  `lvgl_port_resume()` 重新 `EVIOCGRAB` 并请求 configure 重新上屏。
- toast 1.8 s 自动消失；`ui_ask_browser_mode()` 弹层用 `lv_obj_del_async()`
  删除，避免在事件回调里同步删对象。

## 7. 工具（二级列表）与各工具页

首页「工具」进入一个**二级列表**（样式同设置页：无边框行 + 细分隔线 + 右侧 `>`）：

| 行 | 内容 | 数据来源 |
| --- | --- | --- |
| 系统信息 | 系统 · 硬件 · 身份（8 组 40 项，滚动） | `device/sysinfo.sh` → `/tmp/sysinfo.out` |
| 任务管理器 | 进程四列（名称/PID/CPU/内存），点行可结束 | `device/tasks.sh` → `/tmp/tasks.out` |
| CPU 调频 | 三簇频率 + 调频器切换 | **直接读写 sysfs**（1 Hz 实时） |
| 温度监控 | 热区温度（按温度降序，>70℃ 红 / >55℃ 黄） | **直接读 sysfs**（1 Hz 实时） |
| 屏幕截图 | 存当前画面到 `/tmp/screen.bmp` | `lvgl_port_snapshot()` |
| 重启桌面 | 重启 desktop-ui 服务（带确认） | `systemctl restart` |

两类数据源的分工：**需要 fork 一堆工具**的（sysinfo/tasks，~0.4 s）走脚本 + 异步轮询
`#end` 哨兵（`fork+execl` 重定向到结果文件，200 ms 轮询，加载中显示「读取中…」）；
**只是读几个 sysfs 文件**的（CPU/温度）直接在 C 里读写，1 Hz 刷新，不走脚本。

- `device/sysinfo.sh`：`#分区` 标题 + `key|value`。这台机器**不是 Android**（无
  `getprop`/`build.prop`），发行版在 `/etc/os-release`，面板型号在 `/proc/cmdline` 的
  `msm_drm.dsi_display0=`，身份数据在只读挂载的 `/factory_data`。
- `device/tasks.sh`：`#info|…` + `pid|name|cpu%|rss_kb|killable`。CPU% 用两次
  `/proc/<pid>/stat` 采样（Δ(utime+stime)/Δ(总 jiffies)×核数，单核跑满=100%），
  按 CPU 降序取前 40；`killable=0` 的有 pid 1、**内核线程（cmdline 为空）**、
  `systemd*`/`kworker*`/`weston`/`lvgl-ui`/`osk`/`wayland-seat-proxy`/`chrome`。
  - **两个 busybox awk 的坑（实测）**：① 循环里 `getline < file` 不自动关文件，460 个
    进程会把 fd 耗尽、之后 getline 全失败（现象是"一条进程都没有"）→ 必须 `close(f)`；
    ② busybox awk **不接受 `/* */` 注释**，只能用 `#`。
- CPU 调频：3 个 `qcom-cpufreq-hw` policy（0-2 小核 / 3-6 中核 / 7 大核），
  可用调频器 `walt conservative powersave performance schedutil`，切换就是往三个
  `scaling_governor` 写同一个值；当前调频器的按钮描边高亮。
- **调试钩子**：`adb shell kill -USR1 $(pidof lvgl-ui)` → 下一轮主循环把当前帧写成
  `/tmp/screen.bmp`（24 位 BMP，来自 `shadow` 全帧缓冲，行序翻转 + 去掉 X 字节）。
  工具页里的「屏幕截图」是同一个函数。

## 8. 构建 / 部署 / 运行
```powershell
powershell -ExecutionPolicy Bypass -File scripts\build-lvgl.ps1   # → dist\lvgl-ui
powershell -ExecutionPolicy Bypass -File scripts\deploy.ps1
```

```
adb shell systemctl start desktop-ui    # kiosk-enter：mask DJI 服务 + 补丁 weston + 装字体
adb shell systemctl stop desktop-ui     # kiosk-exit：恢复原厂
```

调试：`$SC/desktop-ui.log`、`$SC/logs.sh`。

> zig 默认缓存目录 `%LOCALAPPDATA%\zig` 在部分环境不可写，`build-lvgl.ps1` 会把
> `ZIG_GLOBAL_CACHE_DIR` / `ZIG_LOCAL_CACHE_DIR` 指到 `<repo>\.zig-cache\`。

## 9. 第一代 Cairo 桌面（参照/回退）

单进程、纯 C、无 GUI 框架：xdg_shell 全屏 + Cairo 绘制到 `wl_shm` + 自读触摸。
窗口/触摸/卡片交互设计与 LVGL 版一致，另外多两样 LVGL 版没有的东西：

- 每次 `redraw()` 把当前画面写一份到 **`/tmp/desktop-self.png`**（不看屏排查）。
- 触摸位点指示圈 `draw_touch_dot()`（半径 20，跟手）。

设置页（无线网络/关于）、WiFi 列表页、自绘密码键盘（`KB_ABC`/`KB_SYM`）都在
`src/desktop_ui.c` 里，是 LVGL 版设置功能的原型。

构建：

```
zig.exe cc -target aarch64-linux-gnu.2.35 -O2
  -I sysroot\wl\usr\include -I sysroot\cairo\usr\include\cairo -I src -I tools
  src\desktop_ui.c tools\xdg_shell_min.c
  sysroot\lib\libwayland-client.so.0.20.0 sysroot\lib\libcairo.so.2.11600.0
  -Wl,--allow-shlib-undefined -o dist\desktop-ui
```
