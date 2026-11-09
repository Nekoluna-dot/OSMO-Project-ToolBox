# 外接屏：先复现原厂路径，再集成桌面

**状态：2026-11-09 按用户要求暂停研究，默认禁用。用户已确认独立彩条可见，但复制未完成。**

本目录保留离线逆向、只读采集工具和已撤回的兼容层实验。三套 UI、宿主管理器与 GBM/捕获实验后端
也已保存在仓库，详见 [`../../docs/external-display-copy.md`](../../docs/external-display-copy.md)。
曾进行设备部署和显示服务切换，造成桌面故障后已恢复；没有刷写内核/分区。
这些实验不是可用的复制驱动，不会随常规安装自动启用。

分析结论、文件 SHA256 和反汇编地址见 [`../../docs/external-display-research.md`](../../docs/external-display-research.md)。

## 1. 离线查看厂商 Wayland 请求表

电脑需要 Python 3 和 `pyelftools`：

```sh
python experimental/external-display/inspect-wayland-elf.py /outside-repository/libewbsp_gfx_sender.so
python experimental/external-display/inspect-wayland-elf.py /outside-repository/libdisplay_controller.so --interface weston_qti_extn
```

工具只解析 ELF64 AArch64 文件中的 `wl_interface`/`wl_message` 及重定位；
不 `dlopen`、不运行原厂代码，不连接 Wayland。输出是元数据，不证明请求的语义或安全性。
原厂文件、镜像及完整反汇编保存在仓库外，不随代码发布。

## 2. 日后设备上的只读对照采集（现在不要为了它接相机）

要求：先人工确认原厂两屏/相机正常，原 Weston 配置不变，无 `libwfix` preload。
脚本会**记录**状态，不会替你恢复/启动/停止任何服务。

将 `capture.py` 和 `probe.sh` 放在同一目录后，可人工运行：

```sh
# 仅示例，不是电脑上直接运行的部署命令。
# transient service 不依赖 ADB shell 存活，5 分钟后自动停止。
systemd-run --unit=storycam-display-capture --property=RuntimeMaxSec=330 \
  /usr/bin/python3 /data/local/tmp/storycam-display/capture.py \
  --output /mnt/media_rw/emulated/StoryCam/external-display-captures/stock-run-001 \
  --seconds 300
```

`--output` 必须是**新的目录**，不会复用/覆盖旧记录。默认每 2 秒检测拓扑，变化时保存，
无变化时约每 30 秒保存心跳。内部限制 300 秒（可设 10–900）、默认 48 个快照、32 MiB。
普通外部命令各有 1–3 秒超时；外层 `RuntimeMaxSec` 是进程整体超时的最后保障。
用完停止/自然结束即可，不安装常驻服务，不增加开机项。

一次原厂对照即可：

1. USB 连电脑，启动采集，保留插入前状态。
2. 断开电脑，接显示器；人工记录三块屏实际看到的内容、外屏触摸是否工作。
3. 断开显示器，连回电脑，取回**整个运行目录**。
4. 不改配置、不重启 Weston、不停原厂服务，也不在这次采集中启动测试画面。

保存内容：

- 每次采样的时间、DRM connector `status/enabled/modes`；EDID **实际读取**、长度、SHA256/hex，
  不使用 sysfs 文件 `st_size` 判断是否有 EDID；
- 原始 Wayland scene graph（不再只 grep 两行）；`weston-debug` 超时保留已收到内容，
  超时本身不表示显示失败；
- 输入设备 `eventN`、真实 sysfs 路径、名称、VID/PID、能力位、USB 设备信息，
  以及 udev 中的 `ID_INPUT*`、`LIBINPUT_*`、`WL_OUTPUT*` 等白名单属性；不读/独占触摸事件；
- 显示相关进程、加载的显示库/`libwfix`、白名单环境变量；服务只查状态；
- 原 Weston 配置/启动脚本、关键显示库哈希、两项原厂 display property；
- 有界的 Weston/wfix 日志尾部，以及可读的 DRM debugfs `state/summary`。

**不会**改配置/property、切 mode/rotation、写 DCS/debugfs 控制口、调用亮度 API、
重启服务、抓取屏幕、执行厂商库、读写分区、挂载任何镜像、EVIOCGRAB 或注入输入。
采集目录可能含外屏 EDID 标识、USB 名称、用户窗口标题，**留在设备或仓库外，不上传原始记录**。
不导出全量环境、命令行、`getprop` 或 kernel/BSA 日志，以减少无关隐私材料。

采集器已做电脑 WSL 冒烟测试；**尚未在相机上验收**。sysfs/debugfs 读取或系统命令仍可能
受驱动状态影响，所以保留 systemd 外层超时，不把“只读”解释为零风险。

## 3. 本地测试

```sh
python -m unittest discover -s tests -p 'test_external_display_tools.py' -v
# 可选：原厂 ELF 集成测试，fixture 仍在仓库外
STOCK_DISPLAY_DIR=/outside-repository/stock \
  python -m unittest discover -s tests -p 'test_external_display_tools.py' -v
```

当前 13 个通用离线测试 + 2 个可选原厂 ELF 测试。测试通过不代表物理外屏/触摸已实现。
