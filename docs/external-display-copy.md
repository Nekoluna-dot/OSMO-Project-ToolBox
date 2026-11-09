# 外接显示器进度归档（暂停，2026-11-09）

**这是 UI、管理器和实验后端的进度保存，不是可用的复制功能或新内核驱动。**
用户要求暂缓外屏，优先恢复桌面、蓝牙和 Android。常规桌面继续使用原来的 `deploy/libwfix.so`；
复制服务默认禁用，不为本实验切换 Weston 协议、输出配置或小屏行为。

## 已有内容

- LVGL、Slint 和 Debian GTK 的外屏页面、热插拔选择 UI，共用宿主 JSON/KV 状态。
- `device/external-display.py` 管理 attachment token、仅设备/复制请求、worker 生命周期和日志。
  “仅设备屏幕”忽略本次连接，再插入重新询问；不关闭 DP 电源。
- `src/external_display/mirror.c` 保留 Wayland 输出清单、SHM 截图、厂商 GBM 导入、
  `screen_capture` 与彩条实验，**包含未完成及已弃用路径**。
- 原厂协议 ELF 解析器、限时只读采集器、状态机测试、安装器和回退资料。
- 外屏触摸、仅外屏模式、主屏触控板/26键键盘均未实现。

## 证据与未完成事项

| 项目 | 实际状态 |
| --- | --- |
| LVGL 页面 | 构建并实际渲染过 |
| Slint / Debian 页面 | 已接入，曾构建/语法检查；未完成实机点击验收 |
| 原厂私有 xdg + GBM 彩条 | 用户明确反馈“刚才看到彩条了”；这是单帧输出成功 |
| 目标定位 | 私有 `set_position` 后 scene 只关联 DP，运行时位置为 (1054,0)，不得硬编码 |
| 连续刷新 / 桌面复制 | **未完成**；不能用一次 frame callback 或 service active 替代 |
| 主屏捕获 | 早期 screenshooter 获取过 LVGL 图像；后续多帧超时未解决 |
| `screen_capture` | 收到 buffer_committed 并生成文件，但图像为黑，来源/像素语义尚未确认 |
| 触控映射 | 未实现，双端触控未验收 |

本机 GBM 为 ABGR8888（`0x34324241`），标准 `gbm_bo_map/write` 测试失败；实验使用
厂商 `gbm_perform(0x6, bo, &map)` 和 `gbm_perform(0x24, bo, &metadata_fd)`。
有效私有彩条顺序为：初始空 commit → configure/ack → set_position → attach/commit。
这些结果不证明任意 SHM 不受支持，也不证明复制捕获路径正确。

## 协议兼容与已撤回实验

原厂 `xdg_toplevel` 在 opcode 6 插入 `set_position(uu)`；稳定 `libwfix` 删除它以兼容
Chrome/Slint 等标准客户端。私有客户端不能直接接入这个标准化服务端。

曾尝试保留服务端私有表、在客户端偏移 opcode。该方案**没有验证成功，已经撤回**，
差异仅保留在 `experimental/external-display/rejected/client-opcode-shim.patch`，不参与安装。
简单偏移不够：Wayland 客户端还依赖本地方法签名序列化，多个 marshal 入口和不同 xdg 版本
也不能靠方法数量判断。不得将这份 patch 当作可用兼容库。

## 2026-11-09 桌面恢复

设备启动器被直接推送为 CRLF，首行 `#!/bin/sh\r` 导致入口执行失败（退出码 127）；
同时留下了未验证的 private libwfix 和客户端 preload。恢复操作：

1. 备份故障启动器及 private 库到设备独立恢复目录。
2. 恢复仓库既有 `deploy/libwfix.so`，移除桌面/小屏/QS 的客户端 shim preload。
3. 推送 LF 启动器，逐项核对本地/设备 SHA256，重启桌面。
4. `desktop-ui`、`secondary-ui` active，LVGL 内部截图恢复为首页；物理触控仍需用户确认。
5. `storycam-display` inactive，删除 `external-display-enabled`，不自动继续外屏测试。

稳定 libwfix SHA256：`74287677928415d85cb70ff61e4d7fae14bcf19c20a84535c4a2e0a9159cb2d3`。
不要只依赖 Git 的 eol 属性：直接 ADB push 不会执行 Git 换行规范化。

## 构建、安装与停止

仅保存/检查代码可运行：

```powershell
$env:ZIG='C:\zig\zig.exe'
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-mirror.ps1
# 单独的原厂协议彩条构建，不能部署成标准版后端：
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-mirror.ps1 -Private
```

构建失败不更新产物。两种 ABI 分别输出 `dist/storycam-mirror` 和 `dist/storycam-dp-private`。
标准版本拒绝 `--dp-private`；私有版本只允许 `--inventory`/`--dp-private`。
这些限制只防止错用构建，**不能自动判断所连 Weston 的 ABI**。

安装器拒绝覆盖运行中的桌面/Debian，校验两项原厂显示库哈希，备份被替换文件，
规范化文本换行并校验推送哈希。**默认只安装文件并禁用服务**；仅显式指定
`--enable-experimental` 才建立启用标记，不在这次暂停期间使用此开关。

```sh
python scripts/install-external-display.py --adb /path/to/adb --serial DEVICE
# 可选 --lvgl / --rust 安装各自已构建的 UI；不默认启动桌面。
```

停止：

```sh
systemctl stop storycam-display.service
rm -f /mnt/media_rw/emulated/StoryCam/external-display-enabled
```

安装器不改 Weston 配置、不替换 libwfix、不刷分区、不挂载镜像。
但实验客户端曾引发合成器/桌面异常，不能承诺“不写配置就绝不影响主屏”。

## 恢复研究前必须处理

- GBM DRM fd、metadata fd 的所有权，错误路径、bo/map/params 完整释放。
- `wl_buffer.release` 与 frame callback 分离；当前循环可能过早复写使用中的 buffer。
- `screen_capture` 的源输出、旋转/裁剪、缓存同步、连续 draw、stop/destroy。
- 删除弃用 helper、透明 damage surface 等实验，建立单独有整体超时的彩条工具。
- 标准/私有协议隔离方案先做离线协议测试，不再全局替换稳定桌面显示补丁。
- worker 日志/失活超时和 UI 错误反馈；现有启动超时不保证合成器卡住后画面仍能刷新。

Python 状态/ELF 测试不覆盖 C 的资源生命周期、连续帧或真实输出；构建通过也不代表这些已解决。
原厂二进制、完整反汇编、EDID、窗口标题及设备日志均保留仓库外，不上传 GitHub。
