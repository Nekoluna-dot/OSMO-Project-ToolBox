/* kit.c — UI 库实现。所有 magic number 只在这里出现。 */
#include "kit.h"
#include "ui_font.h"
#include <stdio.h>
#include <string.h>

/* ------------------------------ 字体 ------------------------------ */
const lv_font_t *k_font(int px)      { return ui_font(px); }
const lv_font_t *k_font_bold(int px) { return ui_font_bold(px); }
const lv_font_t *k_num(int px)       { return ui_font_latin(px); }
const lv_font_t *k_meta(int px)      { return ui_font_latin_reg(px); }

/* --------------------------- 纵向居中的唯一依据 ---------------------------
 * FreeType 的中文字体（NotoSansSC）行盒高度 ≈ 字号的 1.4~1.5 倍，字形只占
 * 行盒中间一小段。之前所有 y 都是拿"字号"当"文字高度"拍出来的，结果就是
 * 标题顶到分隔线、箭头悬空、单位错位。所有纵向定位一律用行盒高度算。 */
static int lh(const lv_font_t *f) { return f ? lv_font_get_line_height(f) : 0; }
/* 在高 box_h 的容器里垂直居中一个该字体的行盒，返回 y */
static int vcenter(int box_h, const lv_font_t *f) { return (box_h - lh(f)) / 2; }
/* 两行（主 + 副）的起始 y：整块在容器里居中 */
static void two_line_y(int box_h, const lv_font_t *f_t, const lv_font_t *f_s,
                       int *y_t, int *y_s)
{
    int total = lh(f_t) + 2 + lh(f_s);
    *y_t = (box_h - total) / 2;
    *y_s = *y_t + lh(f_t) + 2;
}

/* ------------------------------ 基元 ------------------------------ */
static lv_obj_t *bare(lv_obj_t *p, int x, int y, int w, int h)
{
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_radius(o, 0, 0);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

lv_obj_t *k_label(lv_obj_t *p, const char *txt, const lv_font_t *f, uint32_t color,
                  int x, int y)
{
    lv_obj_t *l = lv_label_create(p);
    lv_label_set_text(l, txt ? txt : "");
    if (f) lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_obj_set_pos(l, x, y);
    return l;
}

void k_set(lv_obj_t *lbl, const char *txt)
{
    if (!lbl) return;
    const char *old = lv_label_get_text(lbl);
    if (old && txt && !strcmp(old, txt)) return;
    lv_label_set_text(lbl, txt ? txt : "");
}

void k_set_num(lv_obj_t *lbl, const char *txt) { k_set(lbl, txt); }

lv_obj_t *k_rule(lv_obj_t *p, int x, int y, int w, uint32_t color)
{
    lv_obj_t *o = bare(p, x, y, w, 1);
    lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

lv_obj_t *k_pane(lv_obj_t *p, int x, int y, int w, int h, int scroll_ver)
{
    lv_obj_t *o = bare(p, x, y, w, h);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    if (scroll_ver) {
        /* ★ bare() 建完就 clear 了 SCROLLABLE（大部分容器不该滚），这里必须
         *   显式加回来 —— 光设 scroll_dir 是不够的：LVGL 的滚动判定先看
         *   LV_OBJ_FLAG_SCROLLABLE，没有这个标志 scroll_dir 形同虚设。
         *   之前"工具页怎么划都不动"就是这个原因。 */
        lv_obj_add_flag(o, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scroll_dir(o, LV_DIR_VER);
        lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_AUTO);
        lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLL_CHAIN);    /* 到顶/到底别把父级一起拖 */
        lv_obj_set_style_width(o, 3, LV_PART_SCROLLBAR);
        lv_obj_set_style_bg_color(o, lv_color_hex(K_LINE), LV_PART_SCROLLBAR);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_PART_SCROLLBAR);
        lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, LV_PART_SCROLLBAR);
        lv_obj_set_style_pad_right(o, 0, LV_PART_SCROLLBAR);
        lv_obj_set_style_pad_all(o, 0, 0);
        lv_obj_set_style_pad_right(o, 6, 0);              /* 内容右侧让出滚动条位置 */
    }
    return o;
}

lv_obj_t *k_marker(lv_obj_t *p, int x, int y, int h)
{
    lv_obj_t *o = bare(p, x, y, 2, h);
    lv_obj_set_style_bg_color(o, lv_color_hex(K_ACCENT), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

/* ------------------------------ 屏幕骨架 ------------------------------ */
lv_obj_t *k_screen(const char *title, lv_event_cb_t back_cb, const char *action_txt,
                   lv_event_cb_t action_cb, lv_obj_t **out_action)
{
    lv_obj_t *s = lv_obj_create(NULL);
    lv_obj_remove_style_all(s);
    lv_obj_set_style_bg_color(s, lv_color_hex(K_BG), 0);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);

    int tx = K_PAD;
    if (back_cb) {
        /* 苹果式：返回是一枚强调色的细箭头 + 文字，不描边、不占位（不抢标题）。
         * 两段文字的行盒都相对整个 header 居中，这样箭头和文字天然同轴。 */
        lv_obj_t *b = bare(s, K_PAD - 4, (K_HEAD_H - 40) / 2, 74, 40);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(b, back_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, LV_STATE_PRESSED | LV_STATE_DEFAULT);
        k_label(b, "‹", k_font_bold(30), K_ACCENT, 0,
                vcenter(K_HEAD_H, k_font_bold(30)) - (K_HEAD_H - 40) / 2);
        k_label(b, "返回", k_font(K_FS_LABEL), K_ACCENT, 16,
                vcenter(K_HEAD_H, k_font(K_FS_LABEL)) - (K_HEAD_H - 40) / 2);
        tx = K_PAD + 80;
    }
    if (title)
        k_label(s, title, k_font_bold(K_FS_TITLE), K_INK, tx,
                vcenter(K_HEAD_H, k_font_bold(K_FS_TITLE)));

    /* ★ 只要给了 action_txt 就必须**建出按钮**：不少页面是"先建 header，
     *   之后再把回调挂上去"（mk_screen 返回对象，调用方 add_event_cb）。
     *   这里若因为 cb 为空而不建，调用方拿到 NULL 再挂回调就是空指针崩溃。 */
    lv_obj_t *a = NULL;
    if (action_txt) a = k_button(s, K_W - K_PAD - 84, (K_HEAD_H - 34) / 2, 84, action_txt, action_cb, NULL);
    if (out_action) *out_action = a;
    /* header 下沿：整屏唯一的一条横贯细线，作为"内容区开始"的分界 */
    k_rule(s, 0, K_HEAD_H - 1, K_W, K_LINE);
    return s;
}

/* 状态栏：左边机型，右边网络/电量/时间，全部小号，靠一条细线压住。
 * 三种字体混排（CJK/拉丁粗/拉丁常），各自按行盒在 34px 里居中，基线才齐。 */
void k_statusbar(lv_obj_t *scr, const char *left_txt, struct k_status *out)
{
    int y_cjk  = vcenter(K_STATUSBAR, k_font(K_FS_META));
    int y_lat  = vcenter(K_STATUSBAR, k_meta(K_FS_META));
    int y_num  = vcenter(K_STATUSBAR, k_num(K_FS_LABEL));
    lv_obj_t *left  = k_label(scr, left_txt, k_font(K_FS_META), K_FAINT, K_PAD, y_cjk);
    lv_obj_t *wifi  = k_label(scr, "WLAN —", k_font(K_FS_META), K_DIM, 268, y_cjk);
    lv_obj_t *bat   = k_label(scr, "—", k_meta(K_FS_META), K_DIM, 512, y_lat);
    lv_obj_t *clock = k_label(scr, "--:--", k_num(K_FS_LABEL), K_INK, K_W - K_PAD - 52, y_num);
    /* 状态栏三段各自限宽：网络名可能很长（中文 SSID / 长 IP），必须截断，
     * 否则会压到电量和时钟上 —— 三个字叠在一起是最难看的一种失败。 */
    lv_obj_set_width(wifi, 228);
    lv_label_set_long_mode(wifi, LV_LABEL_LONG_DOT);
    lv_obj_set_width(bat, 64);
    lv_obj_set_style_text_align(bat, LV_TEXT_ALIGN_RIGHT, 0);
    if (out) {
        out->left = left; out->wifi = wifi; out->bat = bat; out->clock = clock;
    }
}

/* ------------------------------ 控件 ------------------------------ */
static void row_press_style(lv_obj_t *r)
{
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(r, lv_color_hex(K_PRESS), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_STATE_PRESSED);
}

lv_obj_t *k_nav_row(lv_obj_t *p, int y, int w, const char *idx, const char *title,
                    const char *sub, int primary, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *r = bare(p, 0, y, w, K_ROW_H);
    row_press_style(r);
    if (cb) lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, ud);

    /* 主目标（每屏只允许一个）：加粗、无副标题时再 +2 档字号 */
    const lv_font_t *f_t = primary ? k_font_bold(K_FS_BODY + (sub && *sub ? 2 : 4))
                                   : k_font(K_FS_BODY + (sub && *sub ? 0 : 2));
    int y_t, y_s = 0;
    if (sub && *sub) two_line_y(K_ROW_H, f_t, k_font(K_FS_META), &y_t, &y_s);
    else             y_t = vcenter(K_ROW_H, f_t);

    /* 索引号：琥珀，等宽感；与主文字同一轴线 */
    if (idx && *idx) {
        const lv_font_t *f_i = k_meta(K_FS_META);
        int y_i = (sub && *sub) ? y_t + (lh(f_t) - lh(f_i)) / 2
                                : vcenter(K_ROW_H, f_i);
        k_label(r, idx, f_i, primary ? K_ACCENT : K_FAINT, 0, y_i);
    }

    k_label(r, title, f_t, primary ? K_INK : K_INK2, 34, y_t);
    if (sub && *sub) k_label(r, sub, k_font(K_FS_META), K_FAINT, 34, y_s);

    /* "›" 行盒在行内垂直居中，水平右缩进 16 —— 之前写死 y=5 导致它悬在上半截 */
    const lv_font_t *f_c = k_font(22);
    lv_obj_t *ch = k_label(r, "›", f_c, K_FAINT, 0, vcenter(K_ROW_H, f_c));
    lv_point_t sz;
    lv_txt_get_size(&sz, "›", f_c, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_obj_set_x(ch, w - sz.x - 16);

    k_rule(p, 34, y + K_ROW_H - 1, w - 34, K_LINE2);
    return r;
}

lv_obj_t *k_list_row(lv_obj_t *p, int y, int w, const char *title, const char *sub,
                     lv_event_cb_t cb, void *ud)
{
    lv_obj_t *r = bare(p, 0, y, w, K_ROW_H);
    row_press_style(r);
    if (cb) lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, ud);

    const lv_font_t *f_t = k_font(K_FS_BODY + (sub && *sub ? 0 : 2));
    int y_t, y_s = 0;
    if (sub && *sub) two_line_y(K_ROW_H, f_t, k_font(K_FS_META), &y_t, &y_s);
    else             y_t = vcenter(K_ROW_H, f_t);

    k_label(r, title, f_t, K_INK, 0, y_t);
    if (sub && *sub) k_label(r, sub, k_font(K_FS_META), K_FAINT, 0, y_s);

    const lv_font_t *f_c = k_font(22);
    lv_obj_t *ch = k_label(r, "›", f_c, K_FAINT, 0, vcenter(K_ROW_H, f_c));
    lv_point_t sz;
    lv_txt_get_size(&sz, "›", f_c, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_obj_set_x(ch, w - sz.x - 16);

    k_rule(p, 0, y + K_ROW_H - 1, w, K_LINE2);
    return r;
}

void k_group(lv_obj_t *p, int x, int y, const char *txt)
{
    k_label(p, txt, k_font(K_FS_META + 1), K_DIM, x, y + 2);
}

lv_obj_t *k_val_unit(lv_obj_t *p, int x, int y, int num_px, const char *unit,
                     uint32_t num_color)
{
    /* flex 行：数字宽度随内容变，单位自动跟在右边并垂直居中 */
    lv_obj_t *row = lv_obj_create(p);
    lv_obj_remove_style_all(row);
    lv_obj_set_pos(row, x, y);
    lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_layout(row, LV_LAYOUT_FLEX, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_column(row, 4, 0);

    lv_obj_t *v = lv_label_create(row);
    lv_label_set_text(v, "—");
    lv_obj_set_style_text_font(v, k_num(num_px), 0);
    lv_obj_set_style_text_color(v, lv_color_hex(num_color ? num_color : K_INK), 0);

    if (unit && *unit) {
        lv_obj_t *u = lv_label_create(row);
        lv_label_set_text(u, unit);
        lv_obj_set_style_text_font(u, k_meta(K_FS_META), 0);
        lv_obj_set_style_text_color(u, lv_color_hex(K_FAINT), 0);
    }
    return v;
}

lv_obj_t *k_readout(lv_obj_t *p, int x, int y, int w, const char *label,
                    const char *unit)
{
    (void)w;
    k_label(p, label, k_font(K_FS_META), K_FAINT, x, y);
    return k_val_unit(p, x, y + 16, K_FS_NUM_BIG, unit, K_INK);
}

void k_kv(lv_obj_t *p, int y, int w, const char *key, const char *val, uint32_t val_color)
{
    k_label(p, key, k_font(K_FS_LABEL), K_DIM, 0, y);
    lv_obj_t *v = k_label(p, val, k_font(K_FS_LABEL), val_color, 150, y);
    lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
    lv_obj_set_width(v, w - 150);
}

lv_obj_t *k_button(lv_obj_t *p, int x, int y, int w, const char *txt,
                   lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = bare(p, x, y, w, 34);
    lv_obj_set_style_radius(b, K_R_SM, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(K_LINE), 0);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(b, lv_color_hex(K_INK), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_PRESSED);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    lv_obj_t *l = k_label(b, txt, k_font(K_FS_LABEL), K_INK, 0, 0);
    lv_obj_center(l);
    /* 按下时文字转黑（反白），不需要额外的样式表 */
    lv_obj_set_style_text_color(l, lv_color_hex(K_BG), LV_STATE_PRESSED);
    return b;
}

lv_obj_t *k_switch_row(lv_obj_t *p, int y, int w, const char *title, const char *sub,
                       int on, lv_event_cb_t cb)
{
    int h = (sub && *sub) ? 56 : K_ROW_H;
    lv_obj_t *r = bare(p, 0, y, w, h);
    const lv_font_t *f_t = k_font(K_FS_BODY);
    int y_t, y_s = 0;
    if (sub && *sub) two_line_y(h, f_t, k_font(K_FS_META), &y_t, &y_s);
    else             y_t = vcenter(h, f_t);
    k_label(r, title, f_t, K_INK, 0, y_t);
    if (sub && *sub) k_label(r, sub, k_font(K_FS_META), K_FAINT, 0, y_s);

    lv_obj_t *s = lv_switch_create(r);
    lv_obj_set_pos(s, w - 68, (h - 32) / 2);
    lv_obj_set_size(s, 62, 32);
    lv_obj_set_style_radius(s, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_radius(s, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_radius(s, LV_RADIUS_CIRCLE, LV_PART_KNOB);
    lv_obj_set_style_bg_color(s, lv_color_hex(0x1A1712), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, lv_color_hex(K_GREEN), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s, lv_color_hex(K_GREEN), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(s, LV_OPA_TRANSP, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(s, lv_color_hex(K_INK), LV_PART_KNOB);
    if (on) lv_obj_add_state(s, LV_STATE_CHECKED);
    if (cb) lv_obj_add_event_cb(s, cb, LV_EVENT_VALUE_CHANGED, NULL);
    k_rule(p, 0, y + (sub && *sub ? 56 : K_ROW_H) - 1, w, K_LINE2);
    return s;
}

lv_obj_t *k_slider_row(lv_obj_t *p, int y, int w, const char *title, int max,
                       lv_event_cb_t cb, lv_obj_t **out_val)
{
    lv_obj_t *r = bare(p, 0, y, w, 62);
    const lv_font_t *f_t = k_font(K_FS_LABEL);
    int y_t = 2;
    k_label(r, title, f_t, K_DIM, 0, y_t);
    /* 数值贴右缘右对齐，行盒与标题同轴 */
    const lv_font_t *f_v = k_num(K_FS_LABEL);
    lv_obj_t *v = k_label(r, "—", f_v, K_INK, w - 92,
                          y_t + (lh(f_t) - lh(f_v)) / 2);
    lv_obj_set_width(v, 84);
    lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, 0);

    lv_obj_t *s = lv_slider_create(r);
    lv_obj_set_pos(s, 0, 28);
    lv_obj_set_size(s, w - 8, 24);      /* 命中区 24px，视觉轨道 2px 见下 */
    lv_slider_set_range(s, 0, max);
    lv_obj_set_style_radius(s, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_radius(s, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_radius(s, LV_RADIUS_CIRCLE, LV_PART_KNOB);
    lv_obj_set_style_pad_ver(s, 11, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, lv_color_hex(K_LINE2), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, lv_color_hex(K_ACCENT), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s, lv_color_hex(K_INK), LV_PART_KNOB);
    lv_obj_set_style_pad_all(s, 0, LV_PART_KNOB);
    lv_obj_set_style_width(s, 16, LV_PART_KNOB);
    lv_obj_set_style_height(s, 16, LV_PART_KNOB);
    if (cb) lv_obj_add_event_cb(s, cb, LV_EVENT_RELEASED, NULL);
    if (out_val) *out_val = v;
    return s;
}

lv_obj_t *k_state(lv_obj_t *p, int x, int y, const char *txt, uint32_t color)
{
    const lv_font_t *f = k_font(K_FS_LABEL);
    int y_dot = (lh(f) - 7) / 2;          /* 圆点与文字行盒垂直居中 */
    lv_obj_t *dot = bare(p, x, y + y_dot, 7, 7);
    lv_obj_set_style_bg_color(dot, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    lv_obj_t *l = k_label(p, txt, f, color, x + 15, y);
    return l;
}

/* --------------------------- 页面切换 ---------------------------
 * 为什么要有这个函数：LVGL 8.3 的 lv_scr_load_anim() 会在 display 上挂一个
 * scr_to_load 和一个动画，动画没跑完再调一次，两次的 prev_scr / scr_to_load
 * 会互相覆盖，最后动画回调拿到的是已经被换掉的对象 —— 表现就是随机崩溃
 * （lv_obj_set_pos 解引用野指针）。之前为了稳，全项目退化成 lv_scr_load()
 * 瞬切，代价是完全没有过渡。
 *
 * 这里的做法：动画期间记一个 busy 标志，busy 时再来一次导航就直接落屏
 * （并立刻清掉标志），保证任何时刻只有一段动画在跑。 */
#define K_NAV_MS 180

static lv_timer_t *nav_timer;
static int nav_busy;
static int nav_reverse;     /* 下一次导航用反向动画（返回上一层） */

void k_rev(void) { nav_reverse = 1; }

static void nav_done_cb(lv_timer_t *t)
{
    nav_busy = 0;
    nav_timer = NULL;
    lv_timer_del(t);
}

static void nav_go(lv_obj_t *scr, lv_scr_load_anim_t anim)
{
    if (!scr) { nav_reverse = 0; return; }
    if (scr == lv_scr_act()) { nav_reverse = 0; return; }

    if (nav_reverse) {
        anim = LV_SCR_LOAD_ANIM_MOVE_RIGHT;
        nav_reverse = 0;
    }
    if (nav_busy) {                 /* 上一段还没走完：直接落屏，别叠动画 */
        if (nav_timer) { lv_timer_del(nav_timer); nav_timer = NULL; }
        nav_busy = 0;
        lv_scr_load(scr);
        return;
    }
    nav_busy = 1;
    lv_scr_load_anim(scr, anim, K_NAV_MS, 0, false);
    nav_timer = lv_timer_create(nav_done_cb, K_NAV_MS + 40, NULL);
}

void k_nav(lv_obj_t *scr)      { nav_go(scr, LV_SCR_LOAD_ANIM_MOVE_LEFT); }
void k_nav_back(lv_obj_t *scr) { nav_go(scr, LV_SCR_LOAD_ANIM_MOVE_RIGHT); }
