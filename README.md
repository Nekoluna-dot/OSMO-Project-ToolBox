# StoryCam Desktop

DJI Osmo Action 5 Pro 上的自定义桌面环境：以 kiosk 方式接管屏幕，运行一套
LVGL 8.3 桌面 UI（`lvgl-ui`）和一个独立的专业录像 UI（`rec-cam`）。

> 这是一份**可独立编译**的源码包：包含全部 C 源码、设备端 shell 脚本、
> systemd unit、交叉编译脚本，以及 zig 工具链与预编译依赖库。
> 不需要原始开发目录里的任何东西。

## 快速开始

```powershell
# 1) 编译（在仓库根目录）
powershell -ExecutionPolicy Bypass -File scripts\build-lvgl.ps1     # -> dist\lvgl-ui
powershell -ExecutionPolicy Bypass -File scripts\build-reccam.ps1   # -> dist\rec-cam
powershell -ExecutionPolicy Bypass -File scripts\build-secondary.ps1 # -> dist\secondary-ui

# 2) 部署到相机（USB 连接、adb 可用）
powershell -ExecutionPolicy Bypass -File scripts\deploy.ps1 -Serial 123456789ABCDEF

# 3) 启动桌面
adb -s 123456789ABCDEF shell "systemctl start desktop-ui"
# 回相机（退出 kiosk）：
adb -s 123456789ABCDEF shell "systemctl stop desktop-ui"
```

## 目录

| 目录 | 内容 |
|---|---|
| `src/lvgl_ui/` | 桌面 UI 源码（入口 `main.c`、Wayland 平台层 `lvgl_port.c`、逻辑层 `logic/`、界面 `ui/`、UI 库 `ui/kit/`） |
| `src/secondary_display/` | 342×342 小屏 Wayland UI、共用状态机、设置存取和只读输出探针 |
| `experimental/slint-desktop/` | 实验性 Rust/Slint 桌面、QS 源码及构建支持 |
| `experimental/debian/` | 实验性 Debian 的电脑端 rootfs 构建、触控板/软件指针、网络前端及会话单元 |
| `src/desktop_ui.c` | 旧版单文件桌面（保留参考，不参与编译） |
| `reccam/` | 独立录像 UI（`rec_cam.c`） |
| `device/` | 设备端脚本：kiosk 进出、录像管线、WiFi、热点、屏幕/背光、剪贴板、系统信息… |
| `deploy/` | systemd unit（含小屏服务）、启动器、weston 补丁 shim（`libwfix.so`） |
| `scripts/` | LVGL、录像、小屏、Rust/QS 构建脚本及 `deploy.ps1` |
| `tools/` | `xdg_shell_min` 协议垫片、`btattach_min`、`libwfix` 源码；Zig 工具链按需下载 |
| `vendor/lvgl/` | LVGL 8.3.11 源码（构建时全量编译） |
| `sysroot/` | 交叉链接用的预编译库与头文件（wayland-client / freetype / gbm / gles） |
| `assets/fonts/` | 运行时字体（NotoSansSC Bold/Medium、mdi） |
| `docs/` | 交接文档、构建说明、UI 库说明、屏幕/亮度专题 |

## 可选实验功能

本地 Action-Desktop 的 Rust/Slint 桌面、QS 长按菜单和 Chrome 持久化会话作为可选功能提供；默认仍使用 LVGL，Rust 与 LVGL 可安装共存但不能同时运行。使用 `scripts/build-rust.ps1`、`scripts/build-qs.ps1` 构建后，可在 `deploy.ps1` 中分别指定 `-InstallRust`、`-InstallQs`、`-InstallBrowser`。安装、Chrome 来源、切换、回退与限制见 [实验性 Rust 桌面说明](docs/experimental-rust.md)。

外接显示器研究已暂停，默认禁用：LVGL/Slint/Debian 选择 UI、宿主管理服务及实验后端源码已保留。用户已确认原厂私有协议彩条可见，**桌面复制、连续帧和外屏触控尚未完成**；不替换稳定桌面的显示补丁。现状、已知风险及恢复记录见 [外接显示器研究进度](docs/external-display-copy.md)。

Debian 子系统同样为可选实验功能：安装时选择是否安装及 SD/内置媒体，默认 SD 上新建 16 GiB ext4 镜像；两个桌面均有入口。构建、安装、QS、触控板、配置恢复与限制见 [Debian 子系统说明](docs/experimental-debian.md)。不会复用或修改设备上已有的旧 Debian 镜像。

## 文档

- **[docs/AI-HANDOVER.md](docs/AI-HANDOVER.md)** — 交接主文档：环境、架构、已完成/未完成、所有坑
- **[docs/BUILD.md](docs/BUILD.md)** — 编译链细节、产物、验证方法
- **[docs/ui-kit.md](docs/ui-kit.md)** — UI 库（设计令牌 + 控件）
- **[docs/display-brightness.md](docs/display-brightness.md)** — 背光/亮度专题（含一次黑屏事故的记录）
- **[docs/secondary-display-status.md](docs/secondary-display-status.md)** — 小屏界面、配置、验证与硬件限制
- **[docs/experimental-debian.md](docs/experimental-debian.md)** — Debian 子系统、电脑打包/安装与实机验证
- **[docs/external-display-copy.md](docs/external-display-copy.md)** — 外接显示器复制：UI、原厂逆向依据、安装与限制
- **[docs/external-display-research.md](docs/external-display-research.md)** — 原厂显示栈离线逆向记录

## 设备约定

- 相机序列号：`123456789ABCDEF`（现场可能有第二台设备，**所有 adb 命令都要带 `-s`**）
- 设备端根目录：`/mnt/media_rw/emulated/StoryCam`（SD 卡，exfat）
- 屏幕：主屏 712×400（面板原生 400×712，weston `rotate-270`），副屏 342×342
