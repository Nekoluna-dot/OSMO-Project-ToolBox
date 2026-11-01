# 实验性 Rust / Slint 桌面与浏览器集成

此目录合并自本地 Action-Desktop。Rust 桌面和 QS 按键菜单**仍在测试中**；默认仍为现有 LVGL。两个桌面可以安装在同一设备上，但共用屏幕和 kiosk，不能同时运行。仅针对已解锁 root ADB 的 Action 5 Pro；操作前请备份设备及重要数据。

## 安装与切换

先按原有流程编译并部署 LVGL 和设备脚本，停止桌面并备份 `$SC/bin/desktop-ui-run.sh`、`$SC/kiosk-exit.sh` 以及同名设备文件。下列命令会覆盖这些文件，不会覆盖 `lvgl-ui`，不会自动启动或选择 Rust。需要主机 Python 3 和 adb：

```powershell
adb -s SERIAL shell "systemctl stop desktop-ui"
python scripts/install-experimental.py --serial SERIAL --rust
# 可选：浏览器支持（会覆盖同名浏览器脚本、OSK、运行时库）
python scripts/install-experimental.py --serial SERIAL --browser
```

切换 Rust 并启动（`SC=/mnt/media_rw/emulated/StoryCam`）：

```sh
adb -s SERIAL shell 'echo slint > /mnt/media_rw/emulated/StoryCam/ui-kernel.cfg; systemctl start desktop-ui'
```

切回 LVGL：停止桌面、把该文件写成 `lvgl`，然后启动 desktop-ui。删除文件也会默认使用 LVGL。Rust 未安装时即使选中 slint 也会回退 LVGL。不要同时启动两个桌面。Rust 启动时才启动 QS 服务，退出 kiosk 时停止；长按 QS 三秒进入菜单，可切换内核。QS 会读取设备按键并有电源操作，请先在设备上验证。

Rust 构建源码在 `experimental/slint-desktop/ui-rs`，其 `build.ps1` 使用本地项目原有 Windows 工具链约定：Rust、aarch64 target、`C:\zig` 下 Zig 0.13 和 `C:\bt` 构建目录。在 `experimental/slint-desktop` 下运行该脚本。随附设备端二进制来自本地安装包，并非本次重新构建。

## 浏览器和历史记录

浏览器支持包包含本地 Chrome 会话脚本、软键盘、seat proxy 和运行时库，不包含 Chrome 内核；需自行在设备 `$SC/chrome/chrome` 安装兼容版本。会话脚本使用 `/data/chrome-prof` 持久化历史、Cookie 和登录状态；`/data` 无法写入时回退 `/tmp/chrome-prof`，重启后不会保留。此目录包含敏感个人数据，勿提交 Git。浏览器脚本会结束已有 Chrome/OSK 进程并操作显示和触摸设备，因此仅在桌面会话中使用。Rust 首页可调用浏览器入口；原有 LVGL 的浏览器入口是否存在取决于其版本，本次不替换云端 LVGL 源码或二进制。

## 回退与限制

将 `ui-kernel.cfg` 改为 `lvgl` 并重启 desktop-ui；若异常，停止 desktop-ui，恢复备份的启动器和 kiosk-exit。可手动移除 `storycam-ui`、`qs-daemon` 和 `qs.service` 后执行 `systemctl daemon-reload`。不要删除 `/data/chrome-prof`，除非明确要清除历史和登录信息。现有 deploy 脚本会部署仓库中的启动器和 kiosk-exit；这些脚本只有选择 slint 才启用新桌面。

尚未在实际相机上验证两套桌面切换、QS、浏览器及历史跨重启保存；设备固件、Chrome 和输入设备差异可能影响兼容性。
