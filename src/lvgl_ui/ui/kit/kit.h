/* kit.h — 我们自己的 UI 库（设计令牌 + 基础控件）
 *
 * 为什么要有这一层：之前每个 ui_*.c 各自抄了一套 mk_box / mk_label / mk_pill，
 * 8 个文件 8 套，间距、字号、颜色各写一遍。结果就是"哪一屏都像，但哪一屏都不
 * 统一"，而且想换布局得改 8 个地方。
 *
 * 这一层只做三件事：
 *   1) 设计令牌：颜色、间距、字号、栅格 —— 只有这里有 magic number
 *   2) 基础控件：文字 / 分隔线 / 列表行 / 数值块 / 开关行 / 滑杆行 / 按钮
 *   3) 屏幕骨架：header（返回 + 标题 + 右侧动作）+ 内容区
 *
 * 视觉基调（定死，别再加）：
 *   · 纯黑底，无卡片、无圆角、无阴影、无渐变
 *   · 层级只用三种手段：字重/字号、留白、1px 细线
 *   · 只有一个强调色：琥珀 #d6a032，且只用于索引号、状态点、当前项标记
 *   · 数字用拉丁字体（等宽感），中文用 CJK 字面
 */
#ifndef KIT_H
#define KIT_H

#include "lvgl.h"

/* ---------------- 画布 ---------------- */
#define K_W            712
#define K_H            400
#define K_STATUSBAR    34

/* ---------------- 颜色 ---------------- */
/* ★ 令牌集直接对齐 DJI 的设计系统（从 dji_gui 二进制里抽出来的 StyleSet）：
 *     TotalBlack / TotalWhite / Gray0 / Gray1 / Gray2 / Gray7
 *     BrandYellow / StatusBlue / WarningRed
 *   只有 9 个语义色，没有"随便挑一个灰"的余地。 */
#define K_BG        0x000000   /* TotalBlack */
#define K_INK       0xFFFFFF   /* TotalWhite —— 主文字用纯白（DJI 的做法） */
#define K_INK2      0x999999   /* secondaryLabel（白 60%） */
#define K_DIM       0x8E8E93   /* systemGray */
#define K_FAINT     0x707074   /* tertiaryLabel（白 ~40%，黑底上要能读出来） */
#define K_LINE      0x38383A   /* separator（iOS 不透明分隔线） */
#define K_LINE2     0x2C2C2E   /* Gray0 —— 之前 0x141414 在纯黑上完全看不见 */
#define K_ACCENT    0x0A84FF   /* systemBlue —— 苹果的控件色（返回/滑杆/按钮） */
#define K_YELLOW    0xFFD60A   /* systemYellow —— 只用于"01"索引与录制态 */
#define K_GREEN     0x34C759   /* systemGreen —— iOS 开关的"开" */
#define K_ALERT     0xFF3B30   /* WarningRed */
#define K_OK        0x34C759   /* systemGreen */
#define K_PRESS     0x1A1A1A   /* 按下反馈 */

/* ---------------- 间距 / 栅格 ---------------- */
#define K_PAD       18         /* 屏幕左右留白 */
#define K_GAP       8
#define K_ROW_H     56         /* 列表行高：≈4.4mm，6 行正好占满 400px 屏的左栏 */
#define K_HEAD_H    66         /* header 区高（大标题版，模仿 iOS large title） */

/* ---------------- 圆角 ----------------
 * 苹果/DJI 的做法：**只有"面"才有圆角**（按钮、开关、滑杆、浮层），
 * 列表行仍是通栏直角——给整行加圆角就变成卡片了，那是我们要避开的。 */
#define K_R_XS    3
#define K_R_SM    8
#define K_R_MD    12
#define K_R_LG    16

/* ---------------- 字号 ---------------- */
#define K_FS_TITLE    33
#define K_FS_BODY     19
#define K_FS_LABEL    15
#define K_FS_META     12
#define K_FS_NUM_BIG  30
#define K_FS_NUM      22

/* ---------------- 字体 ---------------- */
const lv_font_t *k_font(int px);       /* 正文/标签：NotoSansSC-Medium */
const lv_font_t *k_font_bold(int px);  /* 标题：NotoSansSC-Bold */
const lv_font_t *k_num(int px);        /* 读数：LiberationSans-Bold */
const lv_font_t *k_meta(int px);       /* 小号拉丁（单位/meta）：LiberationSans-Regular */

/* ---------------- 基础件 ---------------- */
lv_obj_t *k_label(lv_obj_t *p, const char *txt, const lv_font_t *f, uint32_t color,
                  int x, int y);
/* 自动跟随上一行文字改内容（不重建控件） */
void k_set(lv_obj_t *lbl, const char *txt);
void k_set_num(lv_obj_t *lbl, const char *txt);

/* 1px 细线：整个界面的分隔只靠它 */
lv_obj_t *k_rule(lv_obj_t *p, int x, int y, int w, uint32_t color);

/* 空白可容纳区（透明、无边框、可滚动） */
lv_obj_t *k_pane(lv_obj_t *p, int x, int y, int w, int h, int scroll_ver);

/* ---------------- 屏幕骨架 ---------------- */
/* 建一张黑底屏。back_cb 为 NULL 则不画返回键（首页）。 */
lv_obj_t *k_screen(const char *title, lv_event_cb_t back_cb, const char *action_txt,
                   lv_event_cb_t action_cb, lv_obj_t **out_action);
/* 状态栏（首页专用）：机型 + 网络 + 电量 + 时钟。返回各个 label 供刷新用。 */
struct k_status {
    lv_obj_t *left, *wifi, *bat, *clock;
};
void k_statusbar(lv_obj_t *scr, const char *left_txt, struct k_status *out);

/* ---------------- 控件 ---------------- */
/* 纯文字导航行：左索引号（琥珀）+ 主文字 + 右侧 ">"，无边框无底色 */
lv_obj_t *k_nav_row(lv_obj_t *p, int y, int w, const char *idx, const char *title,
                    const char *sub, int primary, lv_event_cb_t cb, void *ud);
/* 双行列表行（设置/工具用）：标题 + 说明，分隔线画在行下沿 */
lv_obj_t *k_list_row(lv_obj_t *p, int y, int w, const char *title, const char *sub,
                     lv_event_cb_t cb, void *ud);
/* 分组标题：小号大写 + 细线 */
void k_group(lv_obj_t *p, int x, int y, const char *txt);
/* 读数块：上方小标签，下方大数字；返回数字 label（单位另起一行小字） */
lv_obj_t *k_readout(lv_obj_t *p, int x, int y, int w, const char *label,
                    const char *unit);
/* 大数字 + 紧跟其后的单位（flex 行，单位永远贴着数字右侧、垂直居中，
 * 数字变宽变窄单位自动跟随 —— 代替手摆 x 偏移造成的重叠/悬空） */
lv_obj_t *k_val_unit(lv_obj_t *p, int x, int y, int num_px, const char *unit,
                     uint32_t num_color);
/* 标签-数值行（系统信息那种） */
void k_kv(lv_obj_t *p, int y, int w, const char *key, const char *val, uint32_t val_color);
/* 扁平按钮：1px 边框，按下变琥珀底黑字 */
lv_obj_t *k_button(lv_obj_t *p, int x, int y, int w, const char *txt,
                   lv_event_cb_t cb, void *ud);
/* 开关行：左标题+说明，右开关 */
lv_obj_t *k_switch_row(lv_obj_t *p, int y, int w, const char *title, const char *sub,
                       int on, lv_event_cb_t cb);
/* 滑杆行：左标签 + 右数值 + 下方细滑杆 */
lv_obj_t *k_slider_row(lv_obj_t *p, int y, int w, const char *title, int max,
                       lv_event_cb_t cb, lv_obj_t **out_val);
/* 状态点 + 文字（"运行中 / 已停止"） */
lv_obj_t *k_state(lv_obj_t *p, int x, int y, const char *txt, uint32_t color);

/* 把某行标记为"当前项"：左侧 2px 琥珀竖线 */
lv_obj_t *k_marker(lv_obj_t *p, int x, int y, int h);

/* ---------------- 页面切换 ----------------
 * 统一入口，别再直接调 lv_scr_load()/lv_scr_load_anim()：
 * k_nav 前进（新页从右侧推入），k_nav_back 后退（旧页向右滑出）。
 * 内部带防重入，连续快点时不会叠动画。 */
void k_nav(lv_obj_t *scr);
void k_nav_back(lv_obj_t *scr);
/* 在"返回上一层"的回调里、调用目标页的 ui_show_xxx() 之前调一次，
 * 让那一跳用反向（右滑）动画。用完自动清掉，不会影响后续跳转。 */
void k_rev(void);

#endif
