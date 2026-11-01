# 软件管理器（未完成，尚未接入桌面）

`device/software-manager.py` 是正在开发的共用后端，并非完整功能：两个桌面的“更多软件”、ZIP 选择、图标显示和长按菜单均**尚未实现**，默认部署不会安装这个后端。请勿将其作为已完成的软件商店使用。

## 实验包格式

ZIP 根目录必须包含 `manifest.json`、`icon.png`、`start.sh`、`stop.sh`，以及包含至少一个文件的 `app/`。`manifest.json` 的必要字段为 `id`、`name`、`version`，例如：

```json
{"id":"example-app", "name":"示例应用", "version":"1.0"}
```

ID 仅能使用小写字母、数字、下划线和连字符，以字母或数字开头，最多 48 字符。包默认安装到 `/data/storydesk/apps/<id>`，该路径须挂载 SD 卡上的 ext4 镜像；镜像未挂载或不匹配时拒绝操作，避免写满 `/data`。拒绝路径穿越、链接、重复路径、过多文件和超过上限的解压内容，并预留 8 MiB 可用空间。安装不执行脚本；启动使用 systemd 临时服务，`start.sh` 应以前台进程运行（例如 `exec ./app/program`），不能把主程序后台化。停止先调用 `stop.sh`，再停止对应的 systemd 服务及其进程组；卸载先停止服务再删除该应用目录。脚本以执行管理器用户的权限运行，实际设备通常为 root，**只可安装完全信任的包**，该格式不是安全沙箱。包内可执行文件需要设置 ZIP Unix 执行权限。

实验性 `storydesk-storage.sh` 默认创建 SD 卡 `StoryCam/storydesk-apps.ext4`（2 GiB），挂载至 `/data/storydesk`。`prepare` 拒绝覆盖已有镜像，`mount` 拒绝遮盖已有文件，`unmount` 拒绝卸载非本项目镜像；`deploy/storydesk-storage.service` 仅为未来部署准备，当前未启用。镜像不应在应用运行时卸载。命令示例（设备端）：`python3 software-manager.py list`，或 `install /path/package.zip`、`start ID`、`stop ID`、`uninstall ID`。仅供开发和测试。

## Clash Verge Rev 2.3.1 的实际限制

官方 ARM64 Debian 包约 46.7 MB，声明安装大小 120231 KiB，依赖 `libwebkit2gtk-4.1-0`、`libgtk-3-0`、`libayatana-appindicator3-1` 和 `openssl`。当前相机 `/data` 仅约 15 MB 空闲，并未发现所需 GTK/WebKit 库；不能仅靠解压就运行官方图形客户端。官方包 SHA-256：`d031f30b2c6b57abf8418ffcfcd7c9523b4ad5d71746deeca17940944d0cff5e`。

对官方程序运行设备动态链接器 `--list` 时，实测首先报缺少 `libwebkit2gtk-4.1.so.0`。尚未完成 Clash Verge 的运行时、触控 UI 与软件包适配，也未更改网络配置。SD ext4 镜像解决容量问题，但不能替代兼容依赖；不能把独立 mihomo 代理核心冒充 Clash Verge 图形客户端。

## 测试状态

主机端单元测试覆盖基本安装、列举、卸载、低空间、未挂载和恶意路径/符号链接拒绝。在当前 `cyttsp5_mt` 设备上，测试了临时 64 MiB SD ext4 镜像的创建、挂载、卸载、重新挂载，以及在其中安装、持久化列举和卸载无害测试包；此前也验证了 systemd 启动/停止。临时文件已清理，未将后端部署到生产目录，也未验证桌面界面或真实应用。
