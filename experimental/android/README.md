# Android 子系统：内核可行性阶段（尚未安装 Android）

目标：ARM64 Android 12，独立存储，类似 Debian 的启动/退出/CPU 恢复和两屏交接；优先原生容器，不用软件模拟器假装高效运行。后续再处理合法来源的 GApps 及适配容器的 superuser。GApps 不代表设备已通过 Google 认证；Kitsune/Magisk 常规 Android boot patch 不能直接用于相机宿主内核。

后续内核源码调研与构建门槛见 [kernel-research.md](kernel-research.md)，候选配置片段为 [kernel-fragment.config](kernel-fragment.config)。

## 实机检查

运行 `python3 experimental/android/probe.py`（推送设备后执行）。只读检查与一次性子进程 namespace 测试，无刷写、无挂载镜像操作。报告在存在阻碍时退出码为 2。

当前 kalama / 5.15.123-ab941：

- 有 Binder IPC / binderfs / ashmem；相机自己的 servicemanager 已使用现有 binder，**不能让 Android 容器复用宿主 binder**。
- `CONFIG_PID_NS`、`CONFIG_SYSVIPC` 未启用；PID/IPC namespace 测试返回 EINVAL。挂载 namespace 可用。当前常规 Waydroid/Redroid 容器不能直接运行。
- 内核设置 KVM=y，但 `/dev/kvm`、已注册 KVM misc 设备缺失；仅有配置项不能证明硬件虚拟化可用。启动参数含 `kvm-arm.mode=protected`。
- 内核由 Android clang 14.0.7/r450784e 编译，启用 full LTO、CFI、MODVERSIONS；内核模块签名不强制。
- 完整原厂备份的 boot_a、boot_b 与当前两个 boot 分区 SHA256 完全一致：`66839d10c4f0b5f5c61af2297dd55be9708d5a8ad3c334b1e0577a88c65840a7`。
- Android boot header v2、4096-byte 页，未压缩 ARM64 kernel 48,335,360 字节。用户已验证恢复刷写路径。此阶段没有刷写任何分区。

## 下一步内核路线

1. 保存当前 config、Module.symvers、DTB/DTBO、boot 和分区映射；仅在电脑仓库外保存厂商文件，不提交固件/校准数据。
2. 寻找/核验匹配的 Android common/Qualcomm/DJI 源码，启用 PID namespace、SYSVIPC/IPC namespace、容器运行时需要的功能。
3. 保持 kernel ABI / CFI / 工具链兼容，比较原厂模块需要的导出符号和 CRC。模块不能加载的候选内核不能直接视为可用。
4. 优先验证临时启动（若 bootloader 支持），否则准备限定 boot 分区的回退步骤后再做受控刷写。不要写整个 UFS、校准、密钥或用户媒体分区。
5. 内核 namespace 验证通过后，才准备 Android 12 rootfs、隔离 binderfs、独立 data 镜像、容器 init 和显示/input 桥接；再验证 GApps、root 及两套桌面入口。

## GPU 关联阻碍

设备树含 `qcom,kgsl-3d0@3d00000` 和 KGSL SMMU，两者的 `status` 实测均为 `no`（并非启用的 `okay`）；当前无 `/dev/kgsl-3d0`、无已绑定 KGSL 驱动/现成 KGSL 模块，`CONFIG_DRM_MSM` 关闭。现有 `msm_drm` renderD128 属于厂商 SDE 显示栈，不代表 Mesa Freedreno 可执行 GPU 渲染。仅装 Mesa 或改 Chromium 参数不足以实现硬件加速。保留 Debian 软件渲染，等待匹配 KGSL 驱动、固件及用户态 ABI 的验证。
