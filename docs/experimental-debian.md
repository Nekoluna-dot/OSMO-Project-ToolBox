# 实验性 Debian 子系统

原生 ARM64 chroot，共用相机内核，不是虚拟机或安全沙箱。只使用可信 rootfs；会话拥有 root 权限。数据放在新的 ext4 镜像 `storycam-debian-v1.img` 中，**不发现、不复用、不修改旧 `debian.img` / `deb.img`**。

## 电脑端构建与安装

先按主 README 部署最新 LVGL/副屏客户端；若使用 Rust 桌面，另构建和安装它。QS 必须构建最新版本：

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build-qs.ps1
```

电脑上准备可信 Debian ARM64 rootfs 压缩包。使用 Linux 或有 ARM64 binfmt/QEMU 的 WSL，以 root 运行：

```sh
bash experimental/debian/build-rootfs.sh /path/debian-rootfs-arm64.tar.xz /path/install/dist/storycam-debian-arm64.tar.gz
```

构建脚本保留输入 Debian 的发行版（bookworm/trixie），使用清华 Debian/security 源，在电脑下载并安装 XFCE、Weston、Xwayland、Onboard、中文字体、Python/Xlib 和 Chromium；禁止包安装时启动服务，不在相机上联网下载依赖。输出 rootfs 与 SHA256 文件，构建产物不进入 Git。

```powershell
python scripts\install-debian.py --adb path\adb.exe --serial SERIAL
# 无人值守：
python scripts\install-debian.py --adb path\adb.exe --serial SERIAL --yes --storage sd --rootfs path\storycam-debian-arm64.tar.gz
```

交互安装会询问是否安装、搜索安装目录及其 dist/rootfs 子目录中的 Debian rootfs，并询问 SD / 内置媒体，默认 SD。创建固定 **16 GiB** 新镜像，检查剩余空间、校验传输 SHA256、验证 ARM64 可执行性；已有新镜像时拒绝覆盖。安装器也可通过 `scripts/install-experimental.py --debian` 调用。普通相机命令采用短超时，16 GiB 建盘单独使用长超时。镜像不写入空间很小的 `/data`。

## 使用

两个桌面有“子系统 → Debian”入口，包含启动、设置和迁移页，分别复用 LVGL kit / Slint Theme。设置在下一次启动生效：

- 核心：`all` 保留当前在线集合；`little` 保留小核和 CPU0；`big` 保留大核和不可下线的 CPU0。
- 调度：schedutil / performance / powersave；固件不支持的值不强行应用。
- 最高频率：0 不限制，或 1200/1800/2400/3200 MHz，按每簇硬件范围钳位。
- swap：0/1/2/**4（默认）**/8 GiB。文件在新 ext4 镜像内，通过独立 loop 设备启用；保留原有 zram。第一次分配可能较慢。

CPU 在线状态、调度和限频在运行前快照，退出/启动失败时 ExecStopPost 尽力恢复，swap 关闭；不修改宿主启动配置，因此重启不自动应用 Debian 性能设置。不绕过温控。部分固件不允许写离线 CPU 簇的频率节点，恢复对这类节点只能尽力执行。

主屏运行单输出 712×400 Weston/Xwayland/XFCE。软件合成与 SHM 避免使用未验证的 GPU 驱动，XFWM 合成关闭；不是远程桌面或逐帧截图显示。不能使用 kiosk-shell 的无座席映射或启动黑色淡入层，否则会出现 Debian 内部有画面而相机无显示的问题。

小屏绘制黑帧、背光节点归零，并成为相对触控板：**横向反转、纵向不变**，轻点左键、双指轻点右键、双指横向/纵向滚动；桌面“小屏触控板设置”可分别调整指针/滚动灵敏度（0.25–4.0），约 1 秒内生效并在 Debian 中持久保存。用透明输入区域的 X11 软件箭头显示鼠标，避免无 wl_pointer 时指针不可见。主屏触摸保持原来的旋转映射。输入按设备名发现，不依赖 eventN；退出释放抓取。

QS 短按息/亮屏，长按打开菜单；触摸和按键均可选择，退出/取消后关闭菜单并停止定时器。Debian 中第一项为“退出子系统”，返回相机桌面；普通桌面的第一项仍是退出桌面。菜单可见时桌面/子系统交出主屏原始触摸，不与菜单抢设备。也可使用 Debian 桌面的 Return to StoryCam 入口退出。

Chromium 在 root chroot 下按要求使用 `--no-sandbox --ozone-platform=x11 --disable-gpu --disable-dev-shm-usage`，桌面入口和 Debian Chromium 配置均设置这些参数。**禁用沙箱降低隔离能力**，只建议访问可信内容。

## 网络、蓝牙与迁移

- Debian 共用宿主网络。桌面 `StoryCam Wi-Fi` GTK 窗口通过本地 UNIX socket 调用现有宿主 Wi-Fi 扫描/连接脚本，支持保存的网络；不启动第二套 NetworkManager/wpa_supplicant 来与宿主争用。DHCP 后同步 guest DNS。网络修改与相机桌面共用。
- 本机使用厂商 BSA 蓝牙栈而非 BlueZ。Debian 新增“蓝牙扫描（实验性）”，已通过 GTK → 宿主 BSA 的真实扫描测试；**配对、音频、蓝牙键鼠尚未接入**，不要启动 guest bluetoothd 抢芯片。实现、构建与限制见 [BSA 蓝牙桥接](experimental-bluetooth.md)。
- 迁移只处理新的 StoryCam 镜像，运行中/空间不足/目标已存在时拒绝执行；复制完成并校验完整 SHA256 后才切换位置配置、删除原始新镜像。大文件操作中请勿断电或拔卡。迁移日志位于 `/run/storycam-debian/migration.log`。

## 小屏手势补充验证（2026-11-05）

- 触控按完整 SYN_REPORT 帧解析，双指加入/先后抬起不产生位置跳变；双指结束不误触左键。SYN_DROPPED 后取消手势并等待全部抬起。
- 点击判断使用各手指最大位移而非累积噪声长度；低灵敏度累计亚像素位移，避免慢速移动被取整吞掉。
- `python -m unittest discover -s tests -p test_debian_gestures.py -v`：15 项通过。
- `tests/debian_input_probe.py` + `tests/debian_touch_device_test.py`：在设备向真实小屏 evdev 注入事件，guest X11 收到一次右键、四次向下滚轮；QS 锁屏抑制输入，唤醒恢复。
- `tests/debian_touchpad_live_test.py`：实时切换灵敏度 0.25/2.0，相同输入使指针分别从 (356,200) 到 (346,210)/(276,280)，测试后恢复原配置。
- **上述是设备上的合成输入测试，不等同于真实手指验收**。仍需用户确认双指轻点/滚动的实际手感。Clash GUI 黑屏尚未解决，临时 WebKit 调试参数已撤回；蓝牙和 GPU 后续继续，不改变默认软件渲染。

## 实机验证与未验证项

在 cyttsp5_mt 主屏 / fts_ts 小屏相机上：

- 电脑清华源依赖打包、SHA256 传输验证、SD 上新建 16 GiB ext4 rootfs 成功。
- LVGL 入口实际启动 Debian；相机主合成器截图中出现 XFCE 和 Chromium 测试页，用户确认显示/触摸可用。不是仅凭进程或 guest 内部截图判定。
- 4 GiB swap 启用/退出移除，zram 保留；相机重启后未残留 Debian 会话/swap。
- Debian 中 QS 菜单息屏后关闭，亮度节点 0→106 唤醒；触摸菜单退出返回 LVGL、释放触摸。小屏滑动使指针 (356,200)→(296,250)，验证横向反转/纵向不变。
- Chromium 156 ARM64 离线依赖安装成功，实际加载本地测试页，主合成器截图可见内容；默认无沙箱。
- 私有 mount namespace 中的 64 MiB 合成镜像迁移、拒绝运行中迁移/覆盖、忽略旧镜像测试通过；**未对用户的完整 16 GiB 镜像做往返迁移**。
- Rust 桌面和 QS 均编译并部署；新子系统页面的 Rust 完整操作链仍需进一步实机验收。
- Wi-Fi GTK 前端已安装；测试时宿主 Wi-Fi 未连接，尚未完成联网/密码连接验收。厂商蓝牙接管和另一种主屏硬件未验证。

日志：`/run/storycam-debian-session.log` 和 `/run/storycam-debian/{weston,xwayland,xfce,input,network}.log`。紧急退出：`systemctl stop storycam-debian`；恢复桌面：`systemctl restart desktop-ui`。不对旧镜像执行任何恢复操作。
