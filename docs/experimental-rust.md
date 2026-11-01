# 实验性 Rust / Slint 桌面与浏览器集成

此目录合并自本地 Action-Desktop。Rust 桌面和 QS 按键菜单**仍在测试中**；默认仍为现有 LVGL。两个桌面可以安装在同一设备上，但共用屏幕和 kiosk，不能同时运行。仅针对已解锁 root ADB 的 Action 5 Pro；操作前请备份设备及重要数据。

## 安装与切换

停止桌面并备份设备文件。下列部署会覆盖 LVGL 二进制及多个设备脚本，不会自动启动或选择 Rust。需要主机 Python 3 和 adb：

```powershell
adb -s SERIAL shell "systemctl stop desktop-ui"
powershell -ExecutionPolicy Bypass -File scripts/build-lvgl.ps1
powershell -ExecutionPolicy Bypass -File scripts/build-reccam.ps1
powershell -ExecutionPolicy Bypass -File scripts/build-rust.ps1
powershell -ExecutionPolicy Bypass -File scripts/build-qs.ps1
# 三个开关可独立选择；新设备的 Chrome 内核从指定目录复制
powershell -ExecutionPolicy Bypass -File scripts/deploy.ps1 -Serial SERIAL -InstallRust -InstallQs -InstallBrowser -ChromeDir D:\Frank\Programs\Action-Desktop\payload\chrome
```

切换 Rust 并启动（`SC=/mnt/media_rw/emulated/StoryCam`）：

```sh
adb -s SERIAL shell 'echo slint > /mnt/media_rw/emulated/StoryCam/ui-kernel.cfg; systemctl start desktop-ui'
```

切回 LVGL：停止桌面、把该文件写成 `lvgl`，然后启动 desktop-ui。删除文件也会默认使用 LVGL。Rust 未安装时即使选中 slint 也会回退 LVGL。不要同时启动两个桌面。安装 `-InstallQs` 后会建立 `$SC/qs-enabled`，LVGL 和 Rust 启动时均会启动 QS 服务，退出 kiosk 时停止；删除该标记并重启桌面可禁用 QS。长按 QS 三秒进入菜单，可切换内核。QS 会读取设备按键并有电源操作，请先在设备上验证。

Rust 源码在 `experimental/slint-desktop/ui-rs`；`build-rust.ps1` 和 `build-qs.ps1` 构建到 `dist/`，部署使用新构建产物。需安装 Rust aarch64-unknown-linux-gnu target、`C:\zig` 下 Zig 0.13，沿用 `C:\bt` 构建目录。LVGL/录像构建可通过环境变量 `ZIG` 指向 Zig；`scripts/get-toolchain.ps1` 下载 0.13。

## 浏览器和历史记录

浏览器支持包包含本地 Chrome 会话脚本、软键盘、seat proxy 和运行时库，不包含 Chrome 内核。安装优先复用设备上已有的 `$SC/chrome/chrome`；如不存在，从 `-ChromeDir` 的 ARM64 Chrome 目录自动复制。如果不指定，使用与仓库并列的 `Action-Desktop/payload/chrome`；二者都不存在时在部署前报错。会话脚本使用 `/data/chrome-prof` 持久化历史、Cookie 和登录状态；`/data` 无法写入时回退 `/tmp/chrome-prof`，重启后不会保留。此目录包含敏感个人数据，勿提交 Git。浏览器脚本会结束已有 Chrome/OSK 进程并操作显示和触摸设备，因此仅在桌面会话中使用。Rust 首页可调用浏览器入口；原有 LVGL 的浏览器入口是否存在取决于其版本，本次不替换云端 LVGL 源码或二进制。

## 回退与限制

将 `ui-kernel.cfg` 改为 `lvgl` 并重启 desktop-ui；若异常，停止 desktop-ui，恢复备份的启动器和 kiosk-exit。可手动移除 `storycam-ui`、`qs-daemon` 和 `qs.service` 后执行 `systemctl daemon-reload`。不要删除 `/data/chrome-prof`，除非明确要清除历史和登录信息。现有 deploy 脚本会部署仓库中的启动器和 kiosk-exit；这些脚本只有选择 slint 才启用新桌面。

实机验证：`cyttsp5_mt` 设备上 LVGL 获取触控，Rust 桌面已由用户确认可触控；两桌面及 QS 服务可启动，Chrome/OSK/代理可启动并使用 `/data/chrome-prof`。尚未验证 QS 按键菜单操作、历史跨重启保存，以及另一台 `fts_ts_3269` 设备上的 Rust 触控和浏览器；固件、Chrome 与输入设备差异可能影响兼容性。
