# UI 库（`src/lvgl_ui/ui/kit/`）

之前每个 `ui_*.c` 里都各有一份 `mk_box / mk_label / mk_pill / mk_screen`，8 个文件
8 套，间距字号颜色各写一遍。改一处风格要动 8 个地方，而且必然漂移。
这一层就是把这堆东西收成**一份**。

## 设计约定（改之前先看这条）

- 纯黑底 `#000000`，**没有卡片**：不做磁贴、不做底衬托盘、不画边框盒子
- **圆角只给"面"**（按钮 8 / toast 12 / 开关胶囊 / 滑杆圆钮）；列表行保持通栏直角，不做卡片
- 没有阴影、没有渐变
- 层级只用三种手段：**字重字号 / 留白 / 1px 细线**
- 强调色 **systemBlue `#0A84FF`**（苹果控件色）；开关"开"用 **systemGreen `#34C759`**；警告 `#FF453A`
- 数字（温度/频率/电量/时间）一律用拉丁字体 `k_num()`，中文用 `k_font()`

被判过"丑"的做法，别再回来：卡片网格、圆角容器、渐变、图标堆叠、每个区块一个框。

## 令牌

| 类别 | 名字 | 值 |
|---|---|---|
| 画布 | `K_W` / `K_H` | 712 × 400 |
| 状态栏 | `K_STATUSBAR` | 34 |
| header | `K_HEAD_H` | 56 |
| 留白 | `K_PAD` / `K_GAP` | 18 / 8 |
| 行高 | `K_ROW_H` | 54（19px 标题 + 12px 副标） |
| 颜色 | `K_BG` `K_INK` `K_INK2` `K_DIM` `K_FAINT` | 黑 / 主字 / 次字 / 说明 / 索引单位 |
| | `K_LINE` `K_LINE2` | 分隔线 / 更弱分隔 |
| | `K_ACCENT` `K_ALERT` `K_OK` `K_PRESS` | 琥珀 / 红 / 绿 / 按下底 |
| 字号 | `K_FS_TITLE` `K_FS_BODY` `K_FS_LABEL` `K_FS_META` `K_FS_NUM` `K_FS_NUM_BIG` | 24 / 19 / 15 / 12 / 22 / 30 |

## 控件

| 接口 | 用途 |
|---|---|
| `k_screen(title, back_cb, action_txt, action_cb, &act)` | 屏幕骨架：文字式返回 + 标题 + 右侧动作；底部一条横贯细线 |
| `k_statusbar(scr, "ACTION 5 PRO", &st)` | 首页状态栏（机型 / WLAN / 电量 / 时钟），返回各 label 供刷新 |
| `k_nav_row(...)` | 首页导航行：琥珀索引号 + 中文 + 大写拉丁副标，无边框 |
| `k_list_row(...)` | 二级列表行（设置/工具） |
| `k_group(p, x, y, "温度 / TEMPERATURE")` | 分组小标题 + 42px 琥珀下划线 |
| `k_readout(p, x, y, w, "CPU", "°C")` | 读数块：小标签 + 30px 数字 + 单位 |
| `k_kv(p, y, w, key, val, color)` | 键值行 |
| `k_button(p, x, y, w, txt, cb, ud)` | 扁平按钮：1px 边框，按下反白 |
| `k_switch_row(...)` | 开关行（标题 + 说明 + 右侧方块开关） |
| `k_slider_row(...)` | 滑杆行（标签 + 数值 + 细滑杆） |
| `k_state(p, x, y, txt, color)` | 状态点 + 文字 |
| `k_rule / k_pane / k_marker / k_label / k_set` | 细线 / 可滚动区 / 琥珀竖标 / 文字 / 改文字 |

## 已迁移

- `ui_home.c` —— 文字型仪表盘：左导航 + 右读数（温度 / 主频 / 电量 USB 电流 / 存储）
- `ui_tools.c` —— header 与工具列表走 kit（系统信息/任务管理器/CPU/温度/充电页沿用 kit header）
- `ui_settings.c` —— header 走 kit，内容从 header 细线下开始
- `ui_ext.c` —— 5 个扩展页 header 走 kit

## 待迁移（下一轮）

`ui_more.c`（AI/雷达）、`ui_gallery.c`、`ui_rdp.c`，以及 `ui_ext.c` 内部的
pill/switch（现在还是自绘的 36px 边框按钮，应换成 `k_button` / `k_switch_row`）。

迁移方法：删掉文件里本地的 `mk_box/mk_label/mk_pill/mk_screen`，`#include "kit/kit.h"`，
把调用点换成上表的接口；`C_BG/C_TEXT/...` 换成 `K_*`。每个文件迁完跑一次
`scripts/build-lvgl.ps1` + 截图对照。
