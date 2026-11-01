# 342×342 小屏 UI

小屏运行独立的 `secondary-ui` Wayland 客户端：通过输出当前模式选择唯一的 342×342 输出，显示时间、日期、电量及电池温度。LVGL 使用黑底琥珀色，Rust/Slint 使用圆角深色卡片和蓝色点缀。无法唯一确定目标输出时进程退出，不会尝试在主屏画面上显示。

小屏顶部下滑会拉出“快捷设置”面板，内有两条粗滑条：**亮度（2%–100%，控制小屏自身背光）** 和 **声音（0–100%，控制系统音量）**。面板滑动带 ease-out 动画，滑条样式随当前桌面风格切换（LVGL 黑底琥珀色，Rust/Slint 深蓝圆角）。音量写入 `desktop-settings.cfg` 的 `volume=` 并调用 `volume.sh set`，桌面侧 `vol_settle` 会重新读取该值、不再把音量改回去。

两个桌面的设置页均有“背屏选项”，共用 `$SC/secondary-display.cfg`：

```ini
enabled=1
timeout=30
brightness=38
```

默认禁用；超时秒数可选 0（永不）、15、30、60、300；`brightness` 为小屏点亮时的背光百分比（2–100，默认 38，对应之前的固定值 96/255）。禁用时不响应小屏触摸；启用后触摸可点亮并重置计时。桌面主屏的亮度节点变为 0 时小屏同步熄灭；此后触摸小屏可以单独唤醒小屏，而不必唤醒主屏，仍遵循小屏超时。主屏恢复时，已启用的小屏恢复显示，未启用的仍保持关闭。QS 守护进程启用时，短按 QS 通过主屏亮度状态实现联动。小屏触控按 `fts_ts` 名称发现，不使用易变的 event 编号，也不抢占输入设备。

## 构建与部署

在仓库根目录执行 `scripts/build-lvgl.ps1`、`scripts/build-reccam.ps1` 和 `scripts/build-secondary.ps1`，然后使用 `scripts/deploy.ps1`。Rust 桌面另执行 `scripts/build-rust.ps1` 并按原说明选择安装。桌面启动器按需启动 `secondary-ui.service`；服务通过 `PartOf=desktop-ui.service` 与桌面一同停止。小屏未安装或服务启动失败不会阻止主桌面启动。

若部署前已有其他桌面安装，请先备份相机上的桌面二进制、`bin/desktop-ui-run.sh`、systemd 单元和配置文件。欲临时停用小屏，进入设置关闭“使用背屏”；紧急回退可停止 `secondary-ui.service`，再恢复备份的启动器和桌面程序。

## 亮度与覆盖检测限制

程序根据 `$SC/screen.map`（默认为 `panel0` 主屏、`panel1` 副屏）写标准 sysfs 亮度，同时在小屏关闭时呈现纯黑帧。点亮时写入 `brightness` 对应的数值（默认 38%→96），下滑面板的亮度滑条实时修改它并持久化到 `secondary-display.cfg`。退出时尽力恢复启动时的小屏亮度。**不发送 DCS 命令**。在部分固件上，sysfs 数值可能变化但面板亮度不变；黑帧在 AMOLED 上可降低发光，但不等于验证硬件真正关闭。背景见 [display-brightness.md](display-brightness.md)。

当前硬件尚未找到可靠的接近/遮挡传感器。触控设备提供接触面积，但尚未取得两种硬件的手掌覆盖标定数据，不能安全地把普通触摸判成遮挡；**覆盖熄屏尚未启用**，以免误触导致小屏频繁黑屏。

## 本机测试记录

在一台 `cyttsp5_mt` 主屏 / `fts_ts` 小屏设备上：

- Wayland 探针发现 400×712 主输出、342×342 小屏；原型收到 342×342 configure 和进入目标输出事件。
- 主机与相机上的状态机测试、相机 SD 卡上共享配置读写测试通过。
- LVGL 与 Rust 桌面切换后小屏服务均 active，共享配置文件保留；切回 LVGL。
- 通过模拟小屏触摸事件验证自动超时后背光节点 `0 → 96`；模拟两次 QS 单击验证主/副节点 `169,96 → 0,0 → 169,96`。
- 顶部下滑面板实机可用：拖动亮度滑条后 `secondary-display.cfg` 写入 `brightness=57`、小屏背光节点变为 `145`；拖动音量滑条后 `desktop-settings.cfg` 写入 `volume=45`、`volume.sh get` 同步为 `45`。

上述数字与 Wayland 事件不是肉眼验收：屏幕显示、真实手指触控、不同固件和另一台 `fts_ts_3269` 主屏设备仍需验证。小屏面板电源是否真实关闭也需现场确认。
