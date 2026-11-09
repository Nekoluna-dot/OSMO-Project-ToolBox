# 原厂 USB-C 外接显示：离线逆向第一轮

## 范围与证据边界

> 本文记录逆向轮次。后续已基于其中“按名称识别输出”和“不使用私有窗口请求”的结论实现首版复制 UI/服务，见
> [external-display-copy.md](external-display-copy.md)；物理外屏仍未验收。

- 用户已确认：原厂系统使用同一根 Type-C 线、同一块带触摸显示器，可以外接输出并三屏独立显示。
- 之前 StoryCam 测试记录过 DP 链路训练及三个 Weston 输出，但**没有外屏物理画面验收**。
- 本轮只在电脑上读取原厂备份 `GeekFlashTool_Readback_20261009215042106/system_a.img`，
  使用 `debugfs` **不带 `-w`** 提取选定文件；没有挂载镜像，没有连接/改动相机。
- 原厂二进制、完整符号/反汇编、镜像及运行记录均留在仓库外：
  `D:/Frank/Programs/external-display-research/`。这里只记录接口事实和可复核位置。
- 下面地址均为相应 ELF 的**链接时虚拟地址**，不是运行时地址；换固件必须先核对哈希。
- 原厂备份中的文件尚未与用户恢复后的设备逐个比对。静态路径存在不代表这次连接一定执行了该分支。

**目标不变**：统一支持 LVGL、Slint、Debian；仅设备屏/复制/仅外屏，外屏触摸、主屏触控板/键盘，
小屏维持既有行为。当前没有实现这些用户功能。

## 1. 原厂是现有 Weston/SDM 用户态栈，不应先刷内核

原厂 `init_display.service` 运行 `/etc/initscripts/init_qti_display start`，脚本执行：

- `setprop vendor.display.max_secondary_fetch_layers 12`
- `setprop vendor.display.disable_system_load_check 1`
- `weston --debug --use-pixman --idle-time=0 ... --config=/etc/xdg/weston/weston.ini`

原 `weston.ini` 主输出为 `DSI-1-61`、`transform=rotate-270`，DP 配置段仍写 `name=DP-1`。
这不意味着运行时输出一定叫 `DP-1`；之前实际输出名是 `DP-79`。
应读取实时输出名称/坐标，不把 connector 名、Weston 输出名、数组下标当成一个东西。

现阶段没有证据需要刷 boot/显示相关分区。也不能再把“三屏资源不够”作为既定结论。

## 2. GUI 的实际提交路径已经定位

```text
/etc/systemd/system/gui.service           sub_gui.service
  DISPLAY_DEVICE=rear-display              DISPLAY_DEVICE=front-display
  dji_gui_on_disp0                         dji_gui_on_disp1
                    ↓
          libewplatform_unity.so
                    ↓
          libewbsp_gfx_sender.so
                    ↓ Wayland
          libweston-desktop + sdm-backend
                    ↓
          SDM / DRM / DSI、DP
```

两个 GUI 服务原厂都设置 `LD_PRELOAD=libqcom_adapter.so`。本轮没有尝试调用这些库。

`libewbsp_gfx_sender.so` 导出了可定位的 C++ 方法：

| 方法/位置 | 静态观察 |
|---|---|
| `WaylandClientSenderPriv::connectServer()` `0x6eb0` | 读 `DISPLAY_DEVICE`，连接 Wayland，枚举 `wl_output`、`zxdg_output_manager_v1` |
| `0x7134–0x723c` | `rear-display` 用名称子串 `DSI-1`，`front-display` 用 `DSI-2`；保存输出逻辑位置/尺寸，并处理 90/270 度尺寸交换 |
| `0x74bc, 0x74d4, 0x7580` 等 | 创建 GBM buffer；不是只用桌面现有的 `wl_shm` 路径 |
| `sendFrame()` `0x8360`，请求在 `0x83c8–0x83dc` | 每帧给 `xdg_toplevel` 发 opcode 6，参数取输出逻辑 X/Y，随后提交 buffer |

这里的 GUI 选屏分支只确认了 DSI-1/DSI-2；**没有发现可直接填 `DISPLAY_DEVICE=DP` 的已验证入口**。
不能把该变量当成现成通用外屏开关。

## 3. 原厂 DP 视频输出的明确路径

原厂 `libgst_frwk_base.so` 中发现并定位到被代码引用的 GStreamer 管线：

| 管线作用 | 内容摘要 | 管线字符串引用地址 |
|---|---|---|
| DP liveview | `lv_dp_config ! waylandsink name=display_dp_sink x=1054 y=0` | `0xeb04` |
| front stream 的外屏分支 | `lv_front_src ! queue ... ! waylandsink ... x=1054 y=0 width=1920 height=1080` | `0x1ec30` |
| 另一内屏分支 | `lv_front_src ... waylandsink ... x=0 y=0 width=712 height=400` | 字符串位于 `0x38970` |
| 342×342 分支 | `lv_rear_src ... waylandsink ... x=712 y=0 width=342 height=342 hflip=true`，另有 fullscreen 版本 | `0x1f330` / `0x1f328` |

`1054 = 712 + 342`，与此前三个输出横向布局相符。
这说明原厂框架包含**给 DP 单独送视频 surface**的实现，不是仅凭 `same-as` 复制整台桌面。
但原厂视频镜像/取景画面与“复制 LVGL/Slint/浏览器/Debian 全部桌面内容”不是同一功能。
上述坐标只用于解释原厂布局，**新实现不得硬编码 1054 或 1920×1080**。

原厂 `libgstwaylandsink.so` 也不是未修改的上游插件：

- `0xc124–0xc160`：输出 name callback 检查名称是否含 `DP`，设置 DP 标志。
- `0xcef0–0xcf2c`：从已记录的 DP 输出信息保存宽高。
- `0xcc70–0xccd4`：判断目标位置是否位于标记的输出区域。
- `0x8b78–0x8b88` / `0x8ef8–0x8f08`：命中后将 destination 宽高设置为 DP 尺寸；
  日志字样为 `dectect dp output coord, reset output to %dx%d`。

因此，“只改一个输出序号”和“复用原厂外屏提交路径”是两回事。
还需对照采集确认哪条管线在用户的原厂连接场景实际运行、动态重插时如何重建。

## 4. 重要的私有协议兼容边界（已交叉核实）

通过解析 ELF `wl_interface`、`wl_message` 与 AArch64 重定位，以下三份原厂文件的
`xdg_toplevel` **15 条请求表逐条相同**：

- `libewbsp_gfx_sender.so`
- `libgstwaylandsink.so`
- `libweston-desktop-10.so.0.0.2`

关键 opcode：

| opcode | 原厂含义 | 参数 |
|---:|---|---|
| 5 | `move` | `ou` |
| 6 | **`set_position`** | **`uu`** |
| 7 | `resize` | `ouu` |
| 10 | `set_maximized` | 无 |
| 12 | `set_fullscreen` | `?o` |
| 14 | `set_minimized` | 无 |

StoryCam `tools/libwfix.c` 为兼容 Chrome/Slint 等标准客户端，会从**服务端**请求表和分派表
删除 `set_position`，使 6 之后恢复标准 opcode：标准 `resize=6`、`set_fullscreen=11`。

后果：**原厂客户端不能直接混用已标准化的 Weston 协议**。
例如原厂 GUI 的 `set_position(uu)` 在该服务端会被当成 `resize(?ouu)`：8 字节参数与
12 字节参数不符。此前日志中的 `message too short ... resize(?ouu)` 与该不匹配吻合。

这是已证实的协议不兼容，**不是**已经证实上次主屏停 logo/物理外屏黑屏的全部根因。
已有桌面通常会停原厂 GUI，但视频服务被重新拉起、或异步 kiosk-exit/enter 交错时，
必须检查实际加载的补丁与连接客户端，不能只看 service active。

下一次原厂 `waylandsink` 彩条测试必须在确认**未加载 libwfix**的原 Weston 上进行；
不能拿现有 patched Weston 做测试，再将协议错误归因于 DP 硬件。

## 5. `same-as` 字符串存在 ≠ 当前 backend 支持所需克隆

`libexec_weston.so.0.0.0` 同时含 `same-as` 解析以及一个明确错误分支：

- `0x765c` 等：解析 `same-as`；
- `0xa9fc–0xaa04`：记录 `Error: independent-CRTC clone mode is not implemented.` 后进入失败路径。

这不证明所有克隆方式都不能用，也没有证明此前运行恰好走到这个分支。
但足以否定“找到 `same-as` 字符串就可以直接用它完成不同尺寸两屏复制”的推断。
需要区分独立输出、同 CRTC 多 head、独立 CRTC 克隆和应用主动提交多个 surface。

## 6. 另发现原厂屏幕控制接口（只解析，未调用）

`libdisplay_controller.so` 中有 `weston_qti_extn` v1 协议：

- opcode 6 `new_set_brightness(uu)`；7/8 `new_power_on/off(u)`；
- opcode 9 `get_display_property(uu)`；还有 AOD/HBM/DLogM 相关请求。

这为后续研究亮度/唤醒的原厂路径提供入口，不代表它适用于任意输出或可安全直接调用。
它可能继续下发厂商控制命令。**本轮不调用任何控制请求，不写 DCS**。
项目历史主屏亮度路径包含 DCS，不能把本轮“未写 DCS”扩张成全项目没有 DCS。

## 7. 已完成的工具与离线检查

见 [`../experimental/external-display/README.md`](../experimental/external-display/README.md)：

- `inspect-wayland-elf.py`：只读 ELF 请求表提取，不运行厂商代码。
- `capture.py` / `probe.sh`：有时限/快照数/字节预算的设备本地采集，未部署。
  修复旧探针的 EDID `-s` 判断、event 编号、无限循环、场景信息被 grep 丢弃的问题。
- `tests/test_external_display_tools.py`：13 个通用测试 + 2 个仓库外原厂 ELF 集成测试全部通过。
- 在电脑 WSL 做了一次单快照冒烟测试；不包含相机实机测试，更不包含显示验收。
- 没有改生产桌面代码、构建/替换设备二进制、修改 Weston 配置或内核。

## 8. 下次有设备时的最短验证顺序

1. **先验收既有功能**：原厂与 LVGL 主屏、小屏、触摸、切换/退出是否正常；不接外屏也应可用。
2. 回到原厂基线后，只运行一次本地只读采集，记录插前/插中/拔后；同步人工记录实际画面。
   对比恢复后的库 SHA256、进程 maps、输出逻辑坐标/尺寸、完整 HID/EDID，不要求反复拔插。
3. 在确认无 `libwfix` 的原厂 Weston 上，运行一个有整体超时的独立视频测试 surface，
   参考原厂 `waylandsink` 路径，但实时选 DP 坐标和尺寸。**不改 `weston.ini`，不重启 compositor，
   不先修改 LVGL**。协议失败/无 DP/超时即停止。
4. 若原厂视频成功、通用 SHM 测试失败，再单独比较 GBM/SHM 与层分配；目前不能提前认定是哪一项。
5. 验证最小原厂路径后，选择兼容边界：隔离/转换厂商与标准协议，或提供独立 compositor 层管理。
   不直接撤掉 Chrome/Slint 需要的兼容补丁，也不永久关闭小屏。
6. 统一三模式/触摸/键盘属于之后的集成阶段，不能用彩条成功替代整体验收。

尚未知：触摸显示器是否枚举为 USB HID、实际 ABS 范围、Wayland seat 映射，及原厂是否支持该外屏触摸。
也没有确定上次主屏异常根因，不能以单次 `awaiting completion` 推导“必须刷分区”。

## 本次分析文件 SHA256

| 文件 | SHA256 |
|---|---|
| `libgst_frwk_base.so` | `3e4c81ecde3b9fed05066fa683e468a8e3ba4134e1a0e3ffab0b463598e94ea6` |
| `libgstwaylandsink.so` | `44050aafa3cc1d8f8f3d8ee8c8bc351887911375741a01ef65ff358fabfee61c` |
| `libewbsp_gfx_sender.so` | `43de61321cbc49d27c999e102af96ff97585c4d52060a70ec676b712ff45759a` |
| `sdm-backend.so` | `207c706c8051e15f8155f6d5ac4395b6389daaa81280008f8078211de5088b40` |
| `libexec_weston.so.0.0.0` | `bbd9c21c70595a23a2b7a62c21ab33552d87b0fe3c6da7e3d018af8567d3d01e` |
| `libweston-desktop-10.so.0.0.2` | `ae99f13adf8b65f008503da7972dd021752881ea6cb91184b603777d345cd9ba` |
| `libdisplay_controller.so` | `d77232c19b6fa6ade45ce368ce37fa159e4e6bb048d28dd8a8c202725a825dd1` |
