# DEVICE-IDENTITY.md — DJI Action 5 Pro 序列号/身份信息地图（2026-10-04 实测）

## 结论一览

| 身份项 | 值（本机） | 存储位置 |
| --- | --- | --- |
| **整机 SN** | `82JXN4800BWCPJ` | factory_data 分区 `/device_id.txt`（14 字节） |
| **主板 SN** | `7VGXN3N00415UW` | factory_data `/board_id.txt` |
| **相机模组 SN** | `7V9FN3Q4A10CSY` | factory_data `/camera/` 下标定文件**文件名**（.bin/.bin_qsc） |
| adb 序列号 | `123456789ABCDEF`（占位符！） | `/data/adb_devid`（16 字节文件，adbd 读取） |
| fastboot 序列号 | `ef43ca3c` | ABL/UEFI 侧（与 adb 不同源，待深挖） |
| WiFi 基础 MAC | `00:90:4c:12:d0:01`（BRCM 参考板默认值） | `/vendor/firmware/nvram.txt` 的 `macaddr=`（421 行） |
| wlan0 运行时 MAC | `0c:9a:e6:2c:2f:45`（私有 OUI，与 nvram 不同） | DJI 守护进程运行时改写/生成 |
| 产线标志 | `APPLE` | factory_data `/Flag.txt` |

SN 格式：统一 14 位大写字母数字（`82JXN4800BWCPJ` / `7VGXN3N00415UW` / `7V9FN3Q4A10CSY`），
首两位疑似产线/机型代码（82 / 7V / 7V）。整机、主板、相机模组三者独立编号。

## 分区与文件细节

```
factory_data (sda9, ext4, 未默认挂载; ro 挂载即可读)
├─ device_id.txt            整机 SN
├─ board_id.txt             主板 SN
├─ Flag.txt                 产线标志 ("APPLE")
├─ camera/
│   ├─ 7V9FN3Q4A10CSY.bin       相机标定（文件名即模组 SN）
│   ├─ 7V9FN3Q4A10CSY_qsc.bin   qsc 标定
│   ├─ imu.cali / barometer.txt / cs.cali / lsc_OTP.txt
│   └─ ...
cali (sda10, 默认挂载在 /cali)
├─ dji/cfg/media_created    (空标记)
└─ wireless/wifi_factory/   (空 — WiFi 标定不在这里，在 nvram.txt)
devinfo (sde50)             "ANDROID-BOOT!" A/B 槽位控制块（非身份数据）
/vendor/firmware/nvram.txt  BCM43752 WiFi 固件 NVRAM，macaddr 在此
```

- `dji_amt`、`dji_blackbox` 等二进制内引用 device_id/serial —— DJI 服务从 factory_data 读取。
- adb 串号与真 SN 脱钩（`/data/adb_devid` 是产线占位值），刷机不影响真身份。
- BT MAC：BSA 栈从 `/data/misc/bluetooth/ble_local_keys` + bsa_server 配置取（未深挖）。

## 对刷 AOSP 的意义

身份/校准数据全部在**独立分区**（factory_data/cali）和 **vendor 固件目录**（nvram.txt）里，
刷 boot/system/vendor 镜像不会碰它们——**天然保留**。AOSP 侧只需把 `ro.serialno` 指向
device_id.txt 的内容（init 脚本一行），nvram.txt 随 vendor 分区走（若重建 vendor 分区，
记得迁移 `/vendor/firmware/nvram.txt` 与 `BCM43752_*.hcd`、`fw_bcm43752a2_pcie_ag.bin`、
`clm_bcm43752a2_pcie_ag.blob` 三个 WiFi/BT 固件文件）。

## 排查小抄

```sh
mount -o ro /dev/sda9 /tmp/fd && cat /tmp/fd/device_id.txt   # 整机 SN（只读挂载）
cat /data/adb_devid                                          # adb 序列号来源
grep macaddr /vendor/firmware/nvram.txt                      # WiFi 基础 MAC
```
