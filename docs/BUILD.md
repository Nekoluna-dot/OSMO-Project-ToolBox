# 编译说明（独立源码包）

这份源码包**自带工具链**，在一台干净的 Windows 机器上解压即可编译，不需要装
Visual Studio、NDK、MSYS2 或任何交叉编译器。

## 0. 先取工具链

```powershell
powershell -ExecutionPolicy Bypass -File scripts\get-toolchain.ps1
```

（zig.exe 169 MB，超过 GitHub 单文件限制，所以不在仓库里，脚本会下载 0.16.0。）

## 1. 前置条件

| 项 | 要求 |
|---|---|
| 操作系统 | Windows 10/11 x64 |
| PowerShell | 5.1 或 7（脚本用 5.1 语法，两者都行） |
| 磁盘 | 约 1.5 GB（zig 缓存会在仓库内 `.zig-cache/`） |
| Python | 不需要（仅截图转换脚本用，可选） |

包内自带：

```
tools/zig-x86_64-windows-0.16.0/zig.exe     交叉编译器（zig 0.16.0）
vendor/lvgl/                                 LVGL 8.3.11 源码
sysroot/lib/libwayland-client.so.0.20.0      预编译 wayland 客户端库
sysroot/lib/libfreetype.so.6.18.1            预编译 FreeType
sysroot/wl/usr/include                       wayland 头文件
sysroot/freetype/usr/include/freetype2       FreeType 头文件
```

## 2. 编译桌面（lvgl-ui）

```powershell
cd <本目录>
powershell -ExecutionPolicy Bypass -File scripts\build-lvgl.ps1
```

脚本做的事：

1. 把 `ZIG_GLOBAL_CACHE_DIR` / `ZIG_LOCAL_CACHE_DIR` / `TEMP` 指到仓库内
   （避免 `%TEMP%` 权限问题导致 zig 失败）
2. 收集全部源文件：
   - `vendor\lvgl\src\**\*.c`（LVGL 全量）
   - `src\lvgl_ui\**\*.c`（**递归**，新增 .c 不用改脚本）
   - `tools\xdg_shell_min.c`
   - 链接输入：`sysroot\lib\libwayland-client.so.0.20.0`、`sysroot\lib\libfreetype.so.6.18.1`
3. 以 `aarch64-linux-gnu.2.35` 为目标编译链接，输出 `dist\lvgl-ui`

成功标志：最后一行 `BUILD_RC=0`，且

```powershell
file dist\lvgl-ui
# ELF 64-bit LSB executable, ARM aarch64, dynamically linked, interpreter /lib/ld-linux-aarch64.so.1
```

编译参数（摘自脚本）：

```
cc -target aarch64-linux-gnu.2.35 -O2 -g
   -I vendor\lvgl
   -I src\lvgl_ui  -I src\lvgl_ui\ui  -I src\lvgl_ui\logic
   -I sysroot\wl\usr\include
   -I sysroot\freetype\usr\include\freetype2
   -I tools
   -DLV_CONF_INCLUDE_SIMPLE -DXDG_SHELL_STANDARD
   -Wl,--allow-shlib-undefined
   -o dist\lvgl-ui
```

## 3. 编译录像 UI（rec-cam）

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build-reccam.ps1
# -> dist\rec-cam
```

它复用桌面的平台层（`lvgl_port.c`、`ui_font.c` 等），入口是 `reccam\rec_cam.c`。

## 4. 常见编译问题

| 现象 | 原因 | 处理 |
|---|---|---|
| `error: libc of the specified target requires dynamic linking` | 加了 `-static` | 去掉 `-static`（glibc target 只能动态链接） |
| `unable to find zig` | `tools\zig-...\zig.exe` 不在 | 确认整个 `tools/` 一起解压 |
| 中文路径乱码 / 脚本解析报错 | `.ps1` 不是 UTF-8 **with BOM** | 用编辑器另存为 UTF-8 BOM（PowerShell 5.1 要求） |
| `warning: '/*' within block comment` | 注释里写了 `device/*.sh` | 无害，可忽略 |
| 编译很慢（首次 3–5 分钟） | zig 在编 LVGL 全量 + 写缓存 | 正常，第二次增量快 |

## 5. 产物核对

```powershell
Get-ChildItem dist | Select Name,Length
# lvgl-ui   ~3.5 MB
# rec-cam   ~3.0 MB
```

推到设备前可先本机验证 ELF 头：

```powershell
& tools\zig-x86_64-windows-0.16.0\zig.exe objdump -f dist\lvgl-ui | Select-Object -First 6
```

## 6. 部署（需要设备）

见 `README.md` 的「快速开始」，或 `docs/AI-HANDOVER.md` §4。
唯一入口是 `scripts\deploy.ps1 -Serial <序列号>`。
