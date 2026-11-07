# 实验性 BSA 蓝牙桥接：扫描阶段

## 已实现和设备验证

- 使用相机正在运行的厂商 `bsa_server`，不启动第二套 bluetoothd，不抢 UART，不切换 GPIO，不刷蓝牙固件。
- `device/bluetooth-bsa.py` 提供 JSON `status` / `scan`。
- `experimental/debian/bsa-probe.c` 在独立短生命周期进程内，用设备本身 `bt_bsa_app` 的导出客户端函数完成传统蓝牙发现；不会进入该程序的 DJI main 或抢原进程控制 socket。构造函数立即清除 preload 环境，避免传递给厂商函数启动的子进程。
- 宿主启动器校验厂商可执行文件 SHA256；已验证版本为 `d58f09db8d40e6343368b7e7e38a2c89b1c4e757f8d1d70fcfa028c2dbcdfe64`。不匹配时拒绝调用 ABI。
- 媒体目录的共享库映射可能被 noexec 拒绝，因此先复制桥接库到 `/run/storycam-bsa`，用 ctypes 检查可加载和版本再启动厂商客户端，避免 LD_PRELOAD 被忽略后误进原 main。
- Camera Python 缺少 fcntl，Toybox flock 仅支持 fd。使用 libc flock 对整个扫描加非阻塞锁，最长 16 秒，加 2 秒 kill 兜底。
- 原厂旧 `app_manager` 示例对当前 BSA 的 GetConfig 返回 status 100，不能使用该示例退出状态判断蓝牙硬件坏了。旧 `bt.sh` 的 `btapp` 是另一套接口，也不能作为 BSA 扫描实现。
- Debian 桌面新增“蓝牙扫描（实验性）”，GTK → `/run/storycam/network.sock` → 宿主桥接。整链路测试扫描到 4 个设备；另一次扫描 1 个，数量取决于附近设备是否可发现。
- LVGL 设置页新增“蓝牙”入口：扫描、设备列表、点击配对、音频输出切换。扫描前会自动检查 BSA socket；相机重启后 `dji_network` 可能启动失败而留下 stale socket，此时脚本会 `reset-failed` 并启动原厂 `dji_bluetooth_service`/`dji_network`，等待 socket 可连接后再扫描，不启动第二套驱动。
- **音频输出现状：原厂 BSA server 在此固件只导出 A2DP 接收端，`BSA_AvEnable` 返回 710，无法作为 AirPods 的 A2DP 发送端；因此“音频输出”只切换系统已有 PulseAudio sink，不会把“已配对”显示为“耳机已出声”。内核 HCI 接管试验仍在隔离脚本中进行，尚未接入桌面。**
- 四项解析测试通过；运行时只向前端返回发现的名称和地址，不传回厂商原始日志，不读出/返回配对密钥。

**尚未完成：配对确认/密码输入、连接和断开、A2DP 音频、HID 键盘鼠标、BLE GATT。** 界面明确标注扫描不等于连接，后端能力字段对这些功能返回 false。测试配对须由用户指定自己的设备，不自动连接扫描到的陌生设备。

## 构建和安装

```sh
zig cc -target aarch64-linux-gnu -shared -fPIC -O2 -Wall -Wextra \
    experimental/debian/bsa-probe.c -o dist/storycam-bsa-probe.so -ldl
python -m unittest discover -s tests -p test_bluetooth_bsa.py -v
```

最新版 Debian 安装器会部署桥接脚本/界面，如果 `dist/storycam-bsa-probe.so` 存在则同时部署。已有设备更新以下文件到 `StoryCam` 后重新启动 Debian：

- `device/bluetooth-bsa.py` → `bluetooth-bsa.py`
- `dist/storycam-bsa-probe.so` → `storycam-bsa-probe.so`
- `experimental/debian/bluetooth-panel.py` → `debian-bluetooth-panel.py`
- 最新 `debian-session.sh`、`debian-network-broker.py`

原厂 BSA 服务必须已开启；工具在服务未运行时明确报错，不使用旧脚本的强杀/上电逻辑。固件二进制和附近设备列表不提交到仓库。

实机整链路验收工具：`tests/debian_bluetooth_probe.py`，在活动 guest 内执行，短暂显示测试窗口，仅输出结果数量。
