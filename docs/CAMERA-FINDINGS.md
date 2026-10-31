> **共享设备知识**（三个项目各留一份副本）：记录的是 DJI Osmo Action 5 Pro 这台设备的
> 实测结论。部分文件路径为历史时期写法（如 `/blackbox/ai`），以当前项目 README 为准。

# 相机新发现（CAMERA-FINDINGS）

> 记录 2026-10-03 前后（seat 代理 / LVGL 桌面迁移 / 相册部署期间）与**相机子系统**相关的
> 新观察、新坑与待办。设备：DJI Osmo Action 5 Pro（`qcs8550_ac204`）。
> 基础硬件/API 见 `CAMERA-PROFILE.md` 与 `AI-HANDOFF-UI.md`，本文只写**新发现**。

---

## 1. qmmf（相机多媒体进程）持续崩溃 —— `/blackbox` 写满的真正元凶之一

### 现象
- `/blackbox/system/coredump/` 反复出现 `core.C3-0-qmmf-m.<pid>.<ts>.v-.tar.gz`，
  单个压缩包 20–50MB（未压缩 core 上百 MB），周期性生成。
- 时间线（本轮实测）：
  - 第一次 `/blackbox` 写满 → DJI 清理器执行 `rm -rf /blackbox/ai`：当时归因于 Chrome core；
  - 第二次写满再次清掉 `/blackbox/ai`：检查发现 coredump 目录 1.5G，
    其中 **`core.qmmf-m.*`（未压缩 1.1GB + 573MB）+ `core.C3-0-qmmf-m.*`（52MB）**，
    Chrome 只有 ~1MB —— **大头是 qmmf（相机服务）**。

### 推断
- qmmf 在相机被 mask/异常状态下会被拉起又崩溃，形成
  「崩溃 → core → 压缩 → 再崩」循环，是 `/blackbox` 填满的主因之一。
- 我们已把运行时迁到相册（SD），`rm -rf /blackbox/ai` 不再伤害我们；
  但 `/blackbox` 写满仍可能破坏 DJI 自身功能（见 §2）。

### 待办
- [ ] 查 `/blackbox/camera/log` 中 qmmf 崩溃原因（脱机时被 mask 导致？还是本来就崩）。
- [ ] 缓解：定期清 `/blackbox/system/coredump/core.*`（browser/osk 脚本已清 chrome 份），
      或尝试改 `/proc/sys/kernel/core_pattern` 把 core 引到 /tmp（DJI 守护可能会改回）。

---

## 2. DJI 磁盘守护对 `/blackbox/camera` 也有 220MB 阈值（目前只告警）

### 实测（dmesg，每 30s 一条）
```
WARNING, path: /blackbox/camera, real size: 925.77MB > 220MB
INFO,    path: /blackbox/camera, size: 925.60MB -> 925.77MB, rate: 0.3333MB/min
```
- `/blackbox/camera` 实测 **926MB**，内容只有 `log/` 与 `uvc-pipeline.status.dot`
  → 增长源基本是**相机日志**，增速 ≈ 0.33MB/min（≈ 19MB/h）。
- 结论：
  1. 存在一个**磁盘占用监控守护**（即执行 `rm -rf /blackbox/ai` 的那个），
     对 `camera` 目录有 **220MB 阈值**，目前**只告警未清理**；
  2. 若继续增长，可能触发对 `camera` 目录的自动清理 → **可能影响相机功能/日志取证**；
  3. 也会把 `/blackbox` 再次推向写满。

### 待办
- [ ] 轮转/清空 `/blackbox/camera/log`（确认哪些子目录可安全删）。
- [ ] 找到该守护的触发逻辑（`clear blackbox by cmd` 字符串所在进程），确认它清理 camera 的条件。

---

## 3. kiosk 恢复流程的新坑：多次 mask/unmask 后 DJI 服务停在 `failed`

### 现象
- 早期（第一次 kiosk 往返）`kiosk-exit.sh` 后 `gui/sub_gui/dji_camera3` = **active**；
- 本轮多次进出后，同样流程结束时三服务 = **failed**（`systemctl is-active` 均 failed），
  相机不会自动工作，需 `systemctl start <svc>` 手动拉起或重启设备。

### 分析
- `kiosk-enter` 用 `systemctl --runtime mask --now` 停服务；
  `kiosk-exit` 用 `--runtime unmask` + `systemctl start`（重试 3 次）。
  多次循环后服务进入 failed 态，`start` 未成功（重试次数/依赖/前次失败状态）。
- `kiosk-exit.sh` 的循环只重试 3 次、每次间隔 2s，若服务启动慢（依赖初始化）会失败退出，
  且没有再次清 failed 状态。

### 待办
- [ ] `kiosk-exit.sh`：`systemctl reset-failed gui sub_gui dji_camera3` 后再 start；
      重试次数提到 5+，并校验 `dji_camera3` 而非 `gui`。
- [ ] LVGL 桌面「相机」卡退出后，应提示/校验相机是否真正恢复。

---

## 4. 相机硬件/库：本轮确认仍在位、未被破坏

- Adreno 库在位：`/usr/lib/libEGL_adreno.so`、`libGLESv2_adreno.so`、
  `libGLESv1_CM_adreno.so`、`libOpenCL_adreno.so`、`libadreno_utils.so`、`libq3dtools_adreno.so`。
- 相机管道描述文件在位：`/blackbox/camera/uvc-pipeline.status.dot`。
- 我们本轮只改了显示/输入（weston 补丁、seat 代理、LVGL、SD 部署），未触碰
  `libdcam`/`libews` 等相机库 → `cam_api.c`（`AI-HANDOFF-UI.md` §相机 C API）仍是
  「桌面内直接出预览」的可用入口。
- 补充：`eglInitialize` 仍失败（`EGL_BAD_ALLOC`，`egl-probe` 实测）→ 硬件 GL 路径依旧不通，
  与相机无关但影响相机预览若想走 GPU 合成。

---

## 5. 相机与 LVGL 桌面的新接口约定

- LVGL 桌面（`src/lvgl_ui/`）的「相机」卡 = **退出 kiosk 并恢复相机**：
  `logic_card(CARD_CAMERA)` → `restore_stock()` → `setsid kiosk-exit.sh` → `g_run=0`。
- 只有**用户点「相机」卡**才恢复原厂；进程被杀/崩溃/weston 重启**不会**恢复
  （`exited_by_user` 门控），避免误拆 kiosk（见 `PITFALLS.md` §H）。
- 恢复入口统一走 `/data/storycam-*.sh` bootstrap（先 remount exec 再跑 SD 脚本）。

---

## 6. 快速排查清单（相机不起/异常时）

```sh
# 1) 服务状态（failed 需手动拉起）
systemctl is-active dji_camera3 gui sub_gui
systemctl reset-failed dji_camera3 gui sub_gui
systemctl start dji_camera3 gui sub_gui

# 2) qmmf 是否又在崩
ls -la /blackbox/system/coredump/
dmesg | grep -i -e qmmf -e camx | tail

# 3) 相机目录是否超阈值（220MB）
du -sh /blackbox/camera
dmesg | grep '/blackbox/camera' | tail -3

# 4) 相机日志（增长源）
ls -la /blackbox/camera/log/
tail -50 /blackbox/camera/log/$(ls -t /blackbox/camera/log/ | head -1)

# 5) 释放空间（保命）
rm -f /blackbox/system/coredump/core.*
df -h /blackbox
```

---

## 7. 关联文档
- `CAMERA-PROFILE.md` —— 设备/相机硬件与系统概况
- `AI-HANDOFF-UI.md` —— 相机 C API（cam_api）与部署
- `GBM-OVERLAY-20261002.md` —— 相机预览之上叠 UI 的结案（不可行，改独占屏）
- `PITFALLS.md` —— `/blackbox` 写满、pkill 自匹配等通用坑
- `SEAT-PROXY.md` / `DESKTOP-UI.md` —— 本轮 LVGL 桌面与输入架构
