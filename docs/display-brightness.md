# 主屏亮度：为什么 sysfs 无效、DCS 能生效但危险

（2026-10-31 实测，代价是一次黑屏 + 重启）

## 1. 常规路径是死的

```sh
echo 120 > /sys/class/backlight/panel0-backlight/brightness
```

内核日志：

```
[drm:dsi_display_set_backlight] truly RM690C0 dsi0 cmd amoled panel set backlight value 120
[drm:dsi_message_tx]           dsi-ctrl-0: backlight command 51 msg aod_status on to return
```

驱动收到了值，但面板被判为 **AOD 状态**，DCS `0x51`（Write Display Brightness）**没有下发**。
`/sys/class/backlight/*/brightness` 变成"只改数字、不动画面"。

清 AOD 的办法全部无效：

| 手段 | 结果 |
|---|---|
| `display_aod_ctr` 写 `0` / `OFF` | 节点值变了，`aod_status on` 照样在 |
| `bl_power` 4 → 0 | 无效 |
| `/sys/class/drm/card0-DSI-1/dpms` | 只读（root 也 Permission denied） |
| `/sys/class/graphics/fb0/blank` | 这台没有 fb0 |
| `systemctl restart init_display`（整屏 modeset） | 无效，两块屏都一样 |

## 2. 真正能到达面板的是 DSI 调试口

```sh
printf '51 01 %02X' 200 > /sys/kernel/debug/dri/0/DSI-1/tx_cmd   # 主屏
printf '51 01 %02X' 200 > /sys/kernel/debug/dri/0/DSI-2/tx_cmd   # 副屏
```

日志会打 `[_sde_debugfs_conn_cmd_tx_write] Command requested for transfer to panel: 51 01 C8`
—— 这条是真的发到面板的，**绕过 aod 检查**。

## 3. ★★ 危险：不要发 0

实测把 `51 01 00` 发给面板后：

- 屏幕变黑；
- 再发 `51 01 FF` **拉不回来**；
- 补发 `29 00`（display on）、`13 00`（normal mode）也没救回来；
- `systemctl restart init_display` 无效；
- **只有整机重启**能把面板恢复（重启后 DJI 默认亮度 99，屏幕正常）。

结论：`0x51 0x00` 会让 RM690C0 进入一个只有上电复位才能退出的状态。
`0x29/0x13` 这类命令不要瞎发，长度字节写错更容易把面板状态机搞坏。

## 4. 现在的策略

- **DCS 停用**（`logic.c` 里 `bl_dcs()` 调用已注释，`screen.sh` / `power-mode.sh` 的 `dcs()` 直接 return）。
- 息屏不依赖亮度：主屏是 AMOLED，**纯黑像素就是不发光**，界面上的黑幕（`ui_ext_poll` 的 overlay）已经能做到真黑。
- 以后若要启用亮度调节，只能：
  1. 值域限制在 **≥ 30**，永不发 0；
  2. 一步一步试，肉眼确认，一次只改一个值；
  3. 出问题先 `reboot`，不要在原地反复发命令。

## 5. 待验证

- 非零值（30/80/150/255）是否真的可见地改变亮度 —— 还没在恢复后的机器上验证过。
- 如果非零值也不变，说明面板在 AOD 下整体忽略 0x51，那就只能走软件调光（整帧压暗；AMOLED 上等效于降亮度，但会压缩灰阶）。
