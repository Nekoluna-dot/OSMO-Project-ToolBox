> **共享设备知识**（三个项目各留一份副本）：记录的是 DJI Osmo Action 5 Pro 这台设备的
> 实测结论。部分文件路径为历史时期写法（如 `/blackbox/ai`），以当前项目 README 为准。

# 坑清单与排障

按模块归类，均为实测踩过的坑。

## A. 设备 / 存储

1. **`/blackbox` 满盘会被清理**：DJI 守护进程在磁盘 ~98% 时执行
   `clear blackbox by cmd: rm -rf /blackbox/ai`（`dmesg` 可见 `T2055`）。
   → 大件（chrome）放 `/blackbox/upgrade`，保持 `/blackbox` 有余量。
2. **`/mnt/media_rw/emulated`（SD 卡）是 exfat `noexec`**：能读写但不能执行程序。
3. **`/tmp` 是 tmpfs，重启即失**：字体缓存、运行配置、输出都要在启动脚本里重建。
4. **`/usr/share/fonts` 只读**：中文字体要放 `$HOME/.fonts`（配合 `HOME=/tmp`）+ `fc-cache -f`。
5. SELinux 是 **Permissive**，一般不会拦截；但仍会在 `dmesg` 打印 `avc: denied`（可忽略）。

## B. adb / 脚本

6. **adb push 不设执行位**：每次 push 后 `chmod 755`。
7. **push 到已存在目录会套一层子目录**：如 push `chrome-libs-full` 到已有 `chrome-libs-full/`
   → 变成 `chrome-libs-full/chrome-libs-full`。先 `rm -rf` 或逐文件推。
8. **Windows 下 `adb shell` 会吞双引号/插值 `$()`**：复杂命令写成 `.sh` 文件 push 后执行；
   PowerShell 里用**单引号**包裹 shell 字符串，或把逻辑放进脚本。
9. **`pkill -f 关键字` 会杀掉自己的 shell**（cmdline 命中）：用 `[k]eyword` 或 `pkill -x`。
10. CRLF：设备端脚本 push 后一律 `sed -i 's/\r$//'`。

## C. weston / 显示

11. **无 `wl_seat`**：registry 没有 seat，Wayland 客户端收不到输入 → 本项目全部自己读 `/dev/input`。
12. **DJI 改过 `xdg_toplevel`**：opcode 6 多一个 `set_position` → 标准客户端（Chrome）opcode 错位崩溃。
    → `libwfix.so` 运行时把解包表 + 实现表前移一格（见 `docs/ARCHITECTURE.md`）。
13. **补丁版 weston 与 DJI GUI 互斥**：DJI GUI 用 `set_position`，被补丁踢 → `Restart=always` 反复重启风暴。
    → kiosk 时 `systemctl --runtime mask --now` 停 DJI GUI，退出再恢复。
14. **手动 `LD_PRELOAD` 起的 weston 会落进 desktop-ui 的 cgroup**，desktop-ui 一退就被 systemd 清掉。
    → 用 `/run/systemd/system/init_display.service.d/wfix.conf` 运行时 drop-in，让 weston 归 systemd 管。
15. **weston 是 DJI 私有 `sdm-backend`**，崩了要 `startweston.sh` 手动起；`--use-pixman` 是 DJI 配置（软件渲染）。

## D. Chrome / 浏览器

16. **GPU 进程起不来**：不关 GPU 时 `GPU process launch failed error_code=1002` → `GPU process isn't usable` 退出。
    → 必须 `--disable-gpu --in-process-gpu --disable-gpu-sandbox`（代价：全软件渲染）。
17. **`--kiosk` 未真正全屏**：窗口 400 高但页面视口仅 344（留 56px 工具栏）。
    → 桥按 `outerHeight-innerHeight+screenY` 对触摸 y 做偏移补偿。
18. **overlay 注入时机**：`Page.addScriptToEvaluateOnNewDocument` 在文档创建期执行，此时
    `documentElement` 还是 null，建 UI 失败。
    → 改为桥**周期性 `Runtime.evaluate` 重注入**（带版本号守卫，可热升级）。
19. **多标签页 keyboard 消失**：overlay 按 page target 注入，桥原先只连一个页面。
    → 桥管理**所有 page target**，给每个注入，触摸只发当前**可见**标签
    （`document.visibilityState==='visible'`）。
20. **输入进不去 iframe/React**：在顶层 DOM 改 `input.value` 够不到 iframe、框架也收不到。
    → overlay 把按键入 `window.__kioskKeys` 队列，桥用 CDP **`Input.insertText`/`dispatchKeyEvent`** 真输入。
21. **触摸读不到**：直接跑 `chrome-kiosk.sh` 时桌面仍 `EVIOCGRAB` 独占设备。
    → 必须走桌面「浏览器」卡片（桌面会释放独占）。
22. **残留/陈旧会话**：`browser-session.sh` 的监督循环会在 weston 重启后又把 chrome 拉起，看起来“自动进浏览器”。
    → kiosk-enter/exit 都清掉残留会话；`browser-session` 带宽限期监督（chree 6s/桥 4s 才重启）。

## E. systemd / 服务

23. **`Restart=always`**：DJI GUI/相机服务被停后会被拉起；且显式 `stop` 不会触发重启，但进程**崩溃**会。
24. **`KillMode=control-group`（默认）**：桌面进程退出会连带杀掉它同 cgroup 的 `kiosk-exit.sh`
    → 只杀了 weston 没起回 → 黑屏。→ `desktop-ui.service` 设 `KillMode=process`。
25. journald 不可用，日志看 `/blackbox/ai/*.log`、`/tmp/*.log`、`logcat`。

## F. WiFi

26. wpa 配置缺 `ctrl_interface` → `wpa_cli` 报 `non-global ctrl_ifname` 连不上。
27. 扫描解析要把同 SSID 取**最高安全级别**，否则 WPA2 误判 OPEN → 走免密分支永远连不上。
28. 密码 <8 位 `wpa_passphrase` 直接失败（`FAIL psk`）。
29. DJI `dji_network`/`wlan_daemon` 会管理网卡，连 STA 前需 `pkill` 相关守护。

## G. 渲染性能

30. **当前全 CPU**：Chrome 软件、weston pixman、desktop-ui cairo 软件。
    → 网页视频软解+软合成，流畅度受限。上 GPU 需修 Chrome GPU 进程（缺 `libvulkan_adreno.so`、
    EGL `eglChooseConfig` 失败）+ weston 换 GL 渲染，风险高，未做。

## H. 合成 wl_seat 代理（wayland-seat-proxy）

31. **`/blackbox` 被 coredump 写满 → `/blackbox/ai` 被整目录删除**。Chrome/qmmf 崩溃时
    `core_pattern=/blackbox/system/coredump/core.*` 会写几十 MB 的核心转储，`/blackbox` 一满，
    DJI 清理器就 `rm -rf /blackbox/ai`（我们全部程序/脚本/字体/补丁都在里面，service 直接失效）。
    → 启动脚本顶部 `ulimit -c 0` + `rm -f /blackbox/system/coredump/core.chrome.*`；
    用 `scripts\deploy-device.ps1` 一键重建；chrome 大件放 `/blackbox/upgrade`。
32. **weston 必须打 libwfix**。没打时 `set_position` 让 xdg 整体错位，Chrome 起来会
    `invalid arguments for xdg_toplevel.resize` 崩。seat 代理不修这个；由 `kiosk-enter.sh` 负责。
33. **客户端 id 不能有缺口**。代理吞掉合成对象的 `new_id`（seat/touch）后，weston 看到 id 不
    连续 → `not a valid new object id`。必须为每个被吞的分配补一条 `wl_display.sync(id)`，
    并吞掉其 `done`/`delete_id`。
34. **合成 seat 被当参数传给真实请求**。如 `wl_data_device_manager.get_data_device(seat)`
    → weston 不认识该 id。触摸-only 下只需 drop 这个请求（丢剪贴板/拖放）。
35. **`pkill -f <关键字>` 在同一条命令里含完整路径时会自杀**（cmdline 命中自己）。
    先把 pkill 单独执行，或用 `[w]ayland-...` 方括号规避，且启动命令与 pkill 分开。
36. **adb push 覆盖可执行文件会丢执行位**；被 `setsid` 起的程序报 `Permission denied`。
    每次 push 后 `chmod 755`（chrome-kiosk.sh 内已自愈）。
37. **代理必须读到真实触摸设备**：`WLSEAT_DEV` 可强制指定（测试用）；生产用默认按名找
    `fts_ts_3269`。桌面 launcher 在浏览器期间已释放 `EVIOCGRAB`，代理才读得到。
38. **只有 touch 能力**：打不了 Chrome 原生 omnibox（那要走 seat keyboard）；overlay 输入仍靠
    CDP。这是当前已知限制。

### H2. 合成 wl_keyboard

39. **`wl_keyboard.key` 的 wire `key` 是原始 evdev scancode（xkb keycode − 8）**，客户端会加回
    8；若发 `keycode+8` 会整体错位（'h' 变 '\'）。`kb_key` 直接发 evdev scancode。
40. **keymap 要用 fd 发**：`wl_keyboard.keymap(format=XKB_V1, fd, size)` 的 fd 走 `SCM_RIGHTS`，
    用 memfd 承载；内容用 `dlopen(libxkbcommon)` 的 `xkb_keymap_new_from_names(evdev/pc105/us)`
    + `get_as_string` 生成（回退：一段带 `include` 的文本让客户端自己编译）。
41. **Chrome 复用 `/tmp/chrome-prof` 且被反复强杀后，会出现键盘焦点异常（按键打不进）**；
    `rm -rf /tmp/chrome-prof` 重启即恢复。正常从桌面进一次不受影响。
42. 非 ASCII（中文）xkb 产不出，桥对含 >0x7F 的文本回退 CDP `Input.insertText`。
45. **qmmf（相机服务）反复崩溃** 产生上百 MB 的 core（`/blackbox` 写满真凶之一，不只 Chrome）。
    详见 `CAMERA-FINDINGS.md` §1。
46. **DJI 守护对 `/blackbox/camera` 有 220MB 阈值**，超限每 30s 告警（相机日志增长 ~19MB/h）；
    暂只告警，但会推高 `/blackbox` 占用。详见 `CAMERA-FINDINGS.md` §2。
47. **多次 kiosk 进出后 DJI 三服务停在 `failed`**，`kiosk-exit` 的 3 次重试拉不起来；
    需 `systemctl reset-failed` 后再 start。详见 `CAMERA-FINDINGS.md` §3。
48. **SD 卡会被 vold 重新 remount 成 noexec**：`sdexec.service` 只保开机一次；
    一切从 SD 启动的入口都要经 `/data/storycam-*.sh`（先 remount exec 再 exec SD 脚本）。
49. **LVGL 同步删除事件源对象会崩**：在对象的事件回调里删它（或其祖先）要用
    `lv_obj_del_async()`；同步 `lv_obj_del` 会 use-after-free（实测 lvgl-ui core）。
43. **窗口模式下点 Chrome 自带「最大化」可全屏**（`set_maximized` 无 seat 参数，正常转发）；
    但 `xdg_toplevel` 的 **move/resize/show_window_menu 带合成 seat 参数，必须 drop**，否则拖动
    标题栏/拉边会让 weston 报 `invalid arguments` 并断开 Chrome。
44. Chrome 自带的窗口「关闭」按钮会杀掉 Chrome，`browser-session.sh` 会在 ~6s 后重新拉起；
    要真正退出用 overlay 的「关闭」（写 `/tmp/browser-exit`）。`BROWSER_KIOSK=1` 可回到全屏 kiosk。

