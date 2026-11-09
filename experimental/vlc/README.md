# libVLC 播放器后端（实验性）

桌面不再直接使用 `gst-launch` 作为视频主路径。`device/vlc-player.c` 使用
**libVLC 3 的 vmem 回调**解封装/解码，向桌面输出固定尺寸的 BGRA/RGBA 原始帧；
视频和图片使用 VLC 主路径；音频目前仍走已验证的 GStreamer/Pulse 路径，
VLC 音频输出在这台设备上尚未验收。播放器是独立子进程，异常退出不会直接杀死 LVGL/Slint；桌面进程本身由
`device/desktop-watchdog.sh` 在崩溃后恢复原厂相机界面。

## 依赖导入

设备没有系统 VLC；从 Debian 12 arm64 手动导入，类似于 Chromium：

- `vlc-bin`, `libvlc5`, `libvlccore9`, `vlc-plugin-base`,
  `vlc-plugin-video-output`, `libvlc-dev`（只用于编译头文件）
- 运行时依赖、插件依赖以及 `libvlc_pulse.so.0` 从 Debian rootfs 复制到
  `StoryCam/vlc-runtime/`；不能只复制 `vlc` 可执行文件。
- 本仓库不提交厂商二进制、完整运行时或反汇编。

在电脑上准备 `sysroot/vlc`（头文件和 libvlc 链接库）后构建：

```powershell
$env:ZIG='C:\zig\zig.exe'
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-vlc-player.ps1
```

运行时使用 Debian 的 `ld-linux-aarch64.so.1`（设备 glibc 不保证 2.36）：
`device/storycam-player.sh` 设置 `LD_LIBRARY_PATH`、`VLC_PLUGIN_PATH` 并调用
`vlc-runtime/lib/ld-linux-aarch64.so.1`。若导入的运行时不存在，脚本自动改用
GStreamer；视频/图片使用相同的原始帧协议。

## 已验证与边界

- 设备上实测 VLC 对 MP4 输出连续 BGRA 帧（一次 15/16 帧），对 JPG 的
  `--still` 输出恰好一帧 1280×800。
- **没有**在物理外接屏、所有编码组合或 AirPods 音频上完成验收。
- LVGL 图片页支持双击 1×/2×和双指缩放；Slint 图片页支持双击和触摸板双指缩放。
- 视频页的 VLC 子进程若启动失败，UI 会回到文件管理；桌面进程崩溃由 watchdog
  恢复原厂界面，但恢复本身仍应在下一次真机运行时复核。
