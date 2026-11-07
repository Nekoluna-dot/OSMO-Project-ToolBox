# Android 子系统：内核调研记录（2026-11-07）

## 结论

当前相机内核不能直接运行 Android 容器：

- `CONFIG_PID_NS`、`CONFIG_IPC_NS`、`CONFIG_SYSVIPC`、`CONFIG_USER_NS` 均未启用；设备上 `unshare -p/-i` 返回 EINVAL。
- 有 Binder/binderfs/ashmem，但宿主 servicemanager 已占用；Android 必须使用独立 binderfs，不能复用。
- 没有 `/dev/kvm`（虽然配置里 KVM=y），不能用 KVM 虚拟机绕过。
- 设备树有 `qcom,kgsl-3d0@3d00000`，但 `status=no`，当前无 `/dev/kgsl-3d0`，`CONFIG_QCOM_KGSL` 未启用；现有 renderD128 是厂商 SDE 显示节点，不是可直接给 Mesa 用的 KGSL。

## 找到的可复用源码

- `LineageOS/android_kernel_ayn_qcs8550`（lineage-24.0）是 5.15.223 GKI 内核，带 `kalamap`/`kalamap-hdk` 设备树兼容串。
- `LineageOS/android_kernel_ayn_qcs8550-modules` 含：
  - `qcom/opensource/graphics-kernel`，构建 `msm_kgsl.ko`，Kconfig 为 `CONFIG_QCOM_KGSL`；
  - display、camera、audio、touch、video、mmrm 等模块；
  - `ayn-drivers`。
- 这些源码不是 DJI 原厂内核；DJI 设备内核是 5.15.123-ab941，AVB/CFI/MODVERSIONS 与 AYN 构建不一定兼容。不能直接加载 AYN 的 `.ko` 到现有内核。

## 下一步（需要实机恢复路径）

1. 在电脑完整构建 AYN 5.15.223 内核 + 模块，先启用 `CONFIG_PID_NS=y`、`CONFIG_IPC_NS=y`、`CONFIG_SYSVIPC=y`、`CONFIG_USER_NS=y`，保持 `CONFIG_QCOM_KGSL=m` 的模块构建。
2. 用 DJI 的 boot/dtbo 备份做临时启动测试，确认能进入相机系统、显示/触摸/存储正常；失败立即刷回已验证的 `boot_a`/`boot_b`（SHA256 `66839d…`）。
3. 验证新内核的 `unshare -p/-i`、独立 binderfs、KGSL 节点和 AYN 模块 vermagic；只有这些通过后才准备 Android 12 rootfs。
4. Android 12 rootfs 计划使用独立 ext4 镜像（类似 Debian），GApps 与 Kitsune Mask 只在镜像内集成；不使用相机系统分区，不修改校准/密钥分区。Kitsune Mask 的常规 boot patch 不适用于这种“共享宿主内核”的容器，root 需要镜像内 `su`/守护进程方案另行验证。
5. 容器仍保留宿主内核；若内核命名空间验证失败，不发布“可运行 Android”的入口。

本文件只是调研结论，**尚未构建/刷写新内核，也未安装 Android/GApps/Kitsune Mask**。GPU 研究依赖 KGSL 驱动和 DT 状态，不能仅靠安装 Mesa 完成。
