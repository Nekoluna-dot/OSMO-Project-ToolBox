/* Settings / WiFi / password screens. Presentation only: every device action
 * goes through the logic_*() API, state comes back via logic_wifi_*(). */
#include "ui.h"
#include "logic.h"
#include "ui_font.h"
#include "kit/kit.h"
#include "ui_debug.h"
#include "../../secondary_display/config.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define SCR_W    712
#define SCR_H    400
#define MARGIN   20
#define TOP_Y    56
#define ROW_H    56
#define ROW_GAP  8
#define NET_ROWS 8
#define NET_ROW_H 44
#define NET_ROW_GAP 6

/* MDI glyphs (ui_font_icon) */
#define IC_ARROW "\xF3\xB0\x81\x8D"
#define IC_CHEV  "\xF3\xB0\x85\x82"
#define IC_WIFI  "\xF3\xB0\x96\xA9"
#define IC_BRIGHT "\xF3\xB0\x83\x9F"
#define IC_VOL   "\xF3\xB0\x8F\xA4"
#define IC_TIME  "\xF3\xB0\x93\x85"

/* same OLED palette as the home screen (ui_home.c): pure black backdrop,
 * unfilled outlined cards, colour only in the accents */
#define C_BG       0x000000
#define C_CARD     0x14120F
#define C_TEXT     0xF2F0EC
#define C_DIM      0x8C8880
#define C_ACCENT K_ACCENT
#define C_ACCENT2  0x8C8880
#define C_KEY      0x14120F
#define C_TRACK    0x232019
#define C_LINE_OPA 0   /* 行分隔线去掉：小屏靠行距分组，线会读成下划线/删除线 */

enum { S_HOME, S_SETTINGS, S_WIFI, S_PW };

static lv_obj_t *scr_set, *scr_wifi, *scr_pw;
static lv_obj_t *set_status;
static lv_obj_t *ac_val;                /* 自动息屏 current value */
static lv_obj_t *dbg_sw;                /* 调试信息开关 */
static lv_obj_t *secondary_sw, *secondary_timeout_val;
static lv_obj_t *vol_slider, *vol_val;  /* 音量 */
static lv_obj_t *wifi_status, *scan_lbl, *wifi_hint;
static lv_obj_t *br_slider, *br_val;
static lv_obj_t *net_list, *net_empty;
static lv_obj_t *net_row[NET_ROWS], *net_ssid[NET_ROWS], *net_info[NET_ROWS];
static struct wifi_net shown[NET_ROWS];
static lv_obj_t *pw_ta, *pw_kb, *pw_title;
static char pw_ssid[64], pw_sec[8];

static int cur = S_HOME;
static int need_view = 1;          /* force one list rebuild */
static unsigned seen_ver;
static int br_updating;            /* guard: programmatic slider update */

static void show_pw(const char *ssid, const char *sec);
static void show_wifi_anim(int back);

/* ------------------------------ builders ------------------------------ */
/* lv_label_set_text() reallocates and invalidates even for identical text;
 * the WiFi view runs every 300 ms, so skip no-op updates. */
static void set_text(lv_obj_t *l, const char *txt)
{
    const char *old = lv_label_get_text(l);
    if (old && strcmp(old, txt) == 0) return;
    lv_label_set_text(l, txt);
}

static lv_obj_t *mk_label(lv_obj_t *p, const char *txt, int px, uint32_t color, int x, int y)
{
    lv_obj_t *l = lv_label_create(p);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, ui_font(px), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_obj_set_pos(l, x, y);
    return l;
}

static lv_obj_t *mk_box(lv_obj_t *p, int x, int y, int w, int h,
                        uint32_t color, lv_opa_t opa, int radius)
{
    lv_obj_t *b = lv_obj_create(p);
    lv_obj_remove_style_all(b);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_radius(b, radius, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(b, opa, 0);
    lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    return b;
}

/* borderless list row: nothing is drawn except a hairline separator, so the
 * OLED stays black (no card outline) */
static lv_obj_t *mk_plate(lv_obj_t *p, int x, int y, int w, int h, int radius)
{
    (void)radius;
    lv_obj_t *b = mk_box(p, x, y, w, h, 0x000000, LV_OPA_TRANSP, 0);
    mk_box(b, 0, h - 1, w, 1, 0xF2F0EC, (lv_opa_t)C_LINE_OPA, 0);
    return b;
}

/* faint highlight while a row is held */
static void row_press_style(lv_obj_t *row)
{
    lv_obj_set_style_bg_color(row, lv_color_hex(0xF2F0EC), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(row, (lv_opa_t)7, LV_STATE_PRESSED);
    lv_obj_set_style_radius(row, 0, LV_STATE_PRESSED);
}

/* flat filled button (the reference UI has no gradients) */
static lv_obj_t *mk_btn(lv_obj_t *p, int x, int y, int w, int h, uint32_t color,
                        const char *txt, int px, uint32_t txt_color,
                        lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = mk_box(p, x, y, w, h, color, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(C_ACCENT2), LV_STATE_PRESSED);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, ui_font(px), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(txt_color), 0);
    lv_obj_center(l);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    return b;
}

static void mk_screen_bg(lv_obj_t *scr)
{
    lv_obj_remove_style_all(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(C_BG), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
}

/* header 统一走 kit：文字式返回 + 一条横贯细线（跟首页/工具同一套）
 * 返回文字与大标题的行盒都相对 header 高度居中，不再拍脑袋定 y */
static void mk_topbar(lv_obj_t *scr, const char *title, lv_event_cb_t back_cb)
{
    lv_obj_t *b = mk_box(scr, K_PAD, (K_HEAD_H - 32) / 2, 76, 32, 0x000000, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(b, back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_set_style_bg_color(b, lv_color_hex(K_PRESS), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_PRESSED);
    const lv_font_t *f_back = ui_font(15);
    mk_label(b, "< 返回", 15, C_DIM, 0, (K_HEAD_H - lv_font_get_line_height(f_back)) / 2 - (K_HEAD_H - 32) / 2);
    const lv_font_t *f_title = ui_font_bold(K_FS_TITLE);
    lv_obj_t *tl = mk_label(scr, title, K_FS_TITLE, C_TEXT, K_PAD + 92,
                            (K_HEAD_H - lv_font_get_line_height(f_title)) / 2);
    lv_obj_set_style_text_font(tl, f_title, 0);
    k_rule(scr, 0, K_HEAD_H - 1, K_W, K_LINE);
}

/* ------------------------------ settings ------------------------------ */
static void br_update_label(int v)
{
    int mx = logic_brightness_max();
    char b[16];
    snprintf(b, sizeof b, "%d%%", mx > 0 ? v * 100 / mx : 0);
    lv_label_set_text(br_val, b);
}

static void br_changed_cb(lv_event_t *e)
{
    if (br_updating) return;
    int v = (int)lv_slider_get_value(lv_event_get_target(e));
    br_update_label(v);
    logic_brightness_set(v);
}

static void br_released_cb(lv_event_t *e)
{
    (void)e;
    if (br_updating) return;
    logic_brightness_commit();
    ui_toast("亮度已保存");
}

static void set_back_cb(lv_event_t *e)   { (void)e; k_rev(); ui_show_home(); }
static void set_wifi_cb(lv_event_t *e)   { (void)e; show_wifi_anim(0); }
static void set_about_cb(lv_event_t *e)  { (void)e; ui_toast("桌面 v0.6 · 全屏模式"); }
static void set_bt_cb(lv_event_t *e)     { (void)e; ui_show_bluetooth(); }
static void set_external_cb(lv_event_t *e) { (void)e; ui_show_external_display(); }

/* ---- auto screen off: tap the row to cycle the timeout ---- */
static const int AC_STEPS[5] = { 0, 15, 30, 60, 300 };
static const char *const AC_TEXT[5] = { "关闭", "15 秒", "30 秒", "1 分钟", "5 分钟" };

static const char *ac_text_of(int sec)
{
    for (int i = 0; i < 5; i++)
        if (AC_STEPS[i] == sec) return AC_TEXT[i];
    return "关闭";
}

static void ac_update_label(void)
{
    if (ac_val) set_text(ac_val, ac_text_of(logic_autoscreen_get()));
}

static void set_autoscreen_cb(lv_event_t *e)
{
    (void)e;
    int cur = logic_autoscreen_get(), next = 0;
    for (int i = 0; i < 5; i++)
        if (AC_STEPS[i] == cur) { next = AC_STEPS[(i + 1) % 5]; break; }
    logic_autoscreen_set(next);
    logic_brightness_commit();          /* the cfg file holds both settings */
    ac_update_label();
    char b[64];
    snprintf(b, sizeof b, "自动息屏：%s", ac_text_of(next));
    ui_toast(b);
}

/* ---- volume slider ---- */
static void vol_changed_cb(lv_event_t *e)
{
    char b[16];
    snprintf(b, sizeof b, "%d%%", (int)lv_slider_get_value(lv_event_get_target(e)));
    set_text(vol_val, b);
}

static void vol_released_cb(lv_event_t *e)
{
    logic_volume_set((int)lv_slider_get_value(lv_event_get_target(e)));
    logic_settings_commit();
}

static void style_slider(lv_obj_t *s);
/* ------------------------- Android-style switches -------------------------
 * Material rules this follows:
 *   - the whole row is the switch (SwitchPreference): tapping anywhere toggles
 *   - the knob is NOT clickable, otherwise it swallows the press and the row
 *     never sees it (that was why the switch did nothing)
 *   - off = grey track + small grey knob, on = accent track + white knob
 *   - a disabled row greys its title, summary and switch together
 *   - navigating to the list is a separate row, like Android's "互联网"
 */
#define SW_TRACK_W 60
#define SW_TRACK_H 26
#define SW_KNOB     18
#define C_SW_OFF    0x1A1712
#define C_SW_KNOB   0xF2F0EC
#define C_SW_OFF_K  0x6B655C

static lv_obj_t *wifi_sw, *net_entry, *net_entry_sub;
static int wifi_on = 1;

static lv_obj_t *mk_switch(lv_obj_t *parent, int x, int y, int on)
{
    lv_obj_t *t = lv_obj_create(parent);
    lv_obj_set_pos(t, x, y);
    lv_obj_set_size(t, SW_TRACK_W, SW_TRACK_H);
    lv_obj_set_style_radius(t, LV_RADIUS_CIRCLE, 0);   /* 胶囊轨道 */
    lv_obj_set_style_bg_color(t, lv_color_hex(on ? K_GREEN : C_SW_OFF), 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(t, 1, 0);
    lv_obj_set_style_border_color(t, lv_color_hex(0x232019), 0);
    lv_obj_set_style_pad_all(t, 0, 0);
    lv_obj_clear_flag(t, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(t, LV_OBJ_FLAG_CLICKABLE);      /* the row handles taps */

    lv_obj_t *k = lv_obj_create(t);
    lv_obj_set_size(k, SW_KNOB, SW_KNOB);
    lv_obj_set_style_radius(k, LV_RADIUS_CIRCLE, 0);   /* 圆形旋钮 */
    lv_obj_set_style_bg_color(k, lv_color_hex(on ? C_SW_KNOB : C_SW_OFF_K), 0);
    lv_obj_set_style_bg_opa(k, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(k, 0, 0);
    lv_obj_set_style_pad_all(k, 0, 0);
    lv_obj_clear_flag(k, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(k, LV_OBJ_FLAG_CLICKABLE);      /* <- the actual bug fix */
    lv_obj_align(k, on ? LV_ALIGN_RIGHT_MID : LV_ALIGN_LEFT_MID, on ? -3 : 3, 0);
    return t;
}

static void sw_paint(lv_obj_t *track, int on)
{
    if (!track) return;
    lv_obj_set_style_bg_color(track, lv_color_hex(on ? K_GREEN : C_SW_OFF), 0);
    lv_obj_set_style_border_color(track, lv_color_hex(on ? K_GREEN : 0x232019), 0);
    lv_obj_t *k = lv_obj_get_child(track, 0);
    if (!k) return;
    lv_obj_set_style_bg_color(k, lv_color_hex(on ? C_SW_KNOB : C_SW_OFF_K), 0);
    lv_obj_align(k, on ? LV_ALIGN_RIGHT_MID : LV_ALIGN_LEFT_MID, on ? -3 : 3, 0);
}

static void secondary_refresh(void)
{
    struct secondary_config config;
    secondary_config_read(SECONDARY_CONFIG_PATH, &config);
    sw_paint(secondary_sw, config.enabled);
    if (secondary_timeout_val) set_text(secondary_timeout_val, ac_text_of(config.timeout));
}

static void secondary_switch_cb(lv_event_t *e)
{
    (void)e;
    struct secondary_config config;
    secondary_config_read(SECONDARY_CONFIG_PATH, &config);
    config.enabled = !config.enabled;
    if (secondary_config_write(SECONDARY_CONFIG_PATH, &config) != 0) { ui_toast("背屏设置保存失败"); return; }
    secondary_refresh();
    ui_toast(config.enabled ? "背屏已开启" : "背屏已关闭");
}

static void secondary_timeout_cb(lv_event_t *e)
{
    (void)e;
    struct secondary_config config;
    secondary_config_read(SECONDARY_CONFIG_PATH, &config);
    int next = 0;
    for (int i = 0; i < 5; i++) if (AC_STEPS[i] == config.timeout) { next = AC_STEPS[(i + 1) % 5]; break; }
    config.timeout = next;
    if (secondary_config_write(SECONDARY_CONFIG_PATH, &config) != 0) { ui_toast("背屏设置保存失败"); return; }
    secondary_refresh();
}

static void net_row_refresh(void)
{
    if (!net_entry) return;
    if (wifi_on) {
        lv_obj_clear_state(net_entry, LV_STATE_DISABLED);
        set_text(net_entry_sub, "点这里选择要连接的网络");
    } else {
        lv_obj_add_state(net_entry, LV_STATE_DISABLED);
        set_text(net_entry_sub, "请先打开无线局域网");
    }
}

static void wifi_row_cb(lv_event_t *e)
{
    (void)e;
    wifi_on = !wifi_on;
    logic_wifi_radio_set(wifi_on);
    sw_paint(wifi_sw, wifi_on);
    net_row_refresh();
    set_text(set_status, wifi_on ? logic_wifi_status() : "已关闭");
    ui_toast(wifi_on ? "无线局域网已开启" : "无线局域网已关闭");
}

static void dbg_row_cb(lv_event_t *e)
{
    (void)e;
    int on = !ui_debug_enabled();
    ui_debug_set(on);
    sw_paint(dbg_sw, on);
    ui_toast(on ? "调试浮层已开启" : "调试浮层已关闭");
}

static void mk_group_label(lv_obj_t *p, int y, const char *txt)
{
    lv_obj_t *l = mk_label(p, txt, 10, 0x565149, MARGIN + 2, y);
    lv_obj_set_style_text_letter_space(l, 2, 0);
}

/* a switch row: tap anywhere to toggle */
static lv_obj_t *mk_switch_row(lv_obj_t *p, int y, int w, const char *title,
                               const char *sub, int on, lv_event_cb_t cb,
                               int enabled, lv_obj_t **out_sub)
{
    lv_obj_t *r = mk_plate(p, MARGIN, y, w, 50, 0);
    if (enabled) {
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        row_press_style(r);
        if (cb) lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, NULL);
    }
    /* 主/副文字整块在 50px 行内居中（按真实行盒高度算，不写死） */
    const lv_font_t *f_t = ui_font(16);
    const lv_font_t *f_s = ui_font(11);
    int total = lv_font_get_line_height(f_t) + 2 + lv_font_get_line_height(f_s);
    int y_t = (50 - total) / 2;
    mk_label(r, title, 16, enabled ? C_TEXT : 0x8C8880, 18, y_t);
    lv_obj_t *s = mk_label(r, sub, 11, enabled ? 0x8C8880 : 0x6B655C, 18,
                           y_t + lv_font_get_line_height(f_t) + 2);
    if (out_sub) *out_sub = s;
    lv_obj_t *sw = mk_switch(r, w - SW_TRACK_W - 18, (50 - SW_TRACK_H) / 2 + 4, on);
    if (!enabled) lv_obj_set_style_bg_opa(sw, (lv_opa_t)140, 0);
    return sw;
}

static void build_settings(void)
{
    scr_set = lv_obj_create(NULL);
    mk_screen_bg(scr_set);
    mk_topbar(scr_set, "设置", set_back_cb);

    const int w = SCR_W - MARGIN * 2;
    /* 42px 行里 16px 标题与 13px 数值的垂直居中 y（按真实行盒算） */
    const lv_font_t *f16 = ui_font(16);
    const lv_font_t *f13 = ui_font(13);
    const int y_lbl = (42 - lv_font_get_line_height(f16)) / 2;
    const int y_val = y_lbl + (lv_font_get_line_height(f16) - lv_font_get_line_height(f13)) / 2;
    /* ★ 设置项早就超过一屏了（自动息屏一直贴在底边被裁）。装进可滚动
     *   容器，顶栏固定，内容整体上下滑。 */
    lv_obj_t *body = k_pane(scr_set, 0, K_HEAD_H + 2, SCR_W, SCR_H - K_HEAD_H - 2, 1);
    int y = 8;

    /* ---------- 网络与连接 ---------- */
    mk_group_label(body, y, "网络与连接");
    y += 16;

    wifi_on = logic_wifi_radio();
    wifi_sw = mk_switch_row(body, y, w, "无线局域网", "未连接",
                            wifi_on, wifi_row_cb, 1, &set_status);
    y += 50 + 4;

    {
        lv_obj_t *r = mk_plate(body, MARGIN, y, w, 42, 0);
        net_entry = r;
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        row_press_style(r);
        lv_obj_add_event_cb(r, set_wifi_cb, LV_EVENT_CLICKED, NULL);
        mk_label(r, "选择网络", 16, C_TEXT, 18, 4);
        net_entry_sub = mk_label(r, "点这里选择要连接的网络", 11, 0x8C8880, 18, 24);
        lv_obj_t *c = mk_label(r, IC_CHEV, 0, 0x6B655C, w - 32, 11);
        lv_obj_set_style_text_font(c, ui_font_icon(20), 0);
    }
    y += 42 + 4;

    {
        lv_obj_t *r = mk_plate(body, MARGIN, y, w, 42, 0);
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        row_press_style(r);
        lv_obj_add_event_cb(r, set_bt_cb, LV_EVENT_CLICKED, NULL);
        mk_label(r, "蓝牙", 16, C_TEXT, 18, 4);
        mk_label(r, "扫描、配对与音频输出", 11, 0x8C8880, 18, 24);
        lv_obj_t *c = mk_label(r, IC_CHEV, 0, 0x6B655C, w - 32, 11);
        lv_obj_set_style_text_font(c, ui_font_icon(20), 0);
    }
    y += 46 + 10;

    /* ---------- 显示与声音 ---------- */
    mk_group_label(body, y, "显示与声音");
    y += 16;
    {
        lv_obj_t *r = mk_plate(body, MARGIN, y, w, 46, 0);
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        row_press_style(r);
        lv_obj_add_event_cb(r, set_external_cb, LV_EVENT_CLICKED, NULL);
        mk_label(r, "外接显示器", 16, C_TEXT, 18, 4);
        mk_label(r, "仅设备屏幕 / 复制屏幕", 11, C_DIM, 18, 25);
    }
    y += 50;

    lv_obj_t *r1 = mk_plate(body, MARGIN, y, w, 42, 0);
    mk_label(r1, "亮度", 16, C_TEXT, 18, y_lbl);
    br_slider = lv_slider_create(r1);
    /* ★ 命中区必须是 24px：之前对象只有 2px 高，视觉上轨道很宽但只有正中
     *   2 个像素能摸到，实际表现就是"亮度调不了"。轨道靠 pad_ver 压细。 */
    lv_obj_set_pos(br_slider, 120, 10);
    lv_obj_set_size(br_slider, 440, 24);
    lv_slider_set_range(br_slider, 8, logic_brightness_max());
    lv_slider_set_value(br_slider, logic_brightness_get(), LV_ANIM_OFF);
    style_slider(br_slider);
    lv_obj_add_event_cb(br_slider, br_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(br_slider, br_released_cb, LV_EVENT_RELEASED, NULL);
    br_val = mk_label(r1, "--", 13, 0xC9C5BF, w - 58, y_val);

    y += 42 + 4;
    lv_obj_t *rv = mk_plate(body, MARGIN, y, w, 42, 0);
    mk_label(rv, "音量", 16, C_TEXT, 18, y_lbl);
    vol_slider = lv_slider_create(rv);
    lv_obj_set_pos(vol_slider, 120, 10);
    lv_obj_set_size(vol_slider, 440, 24);
    lv_slider_set_range(vol_slider, 0, 100);
    lv_slider_set_value(vol_slider, logic_volume_get(), LV_ANIM_OFF);
    style_slider(vol_slider);
    lv_obj_add_event_cb(vol_slider, vol_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(vol_slider, vol_released_cb, LV_EVENT_RELEASED, NULL);
    vol_val = mk_label(rv, "--", 13, 0xC9C5BF, w - 58, y_val);

    y += 42 + 4;
    lv_obj_t *r2 = mk_plate(body, MARGIN, y, w, 42, 0);
    lv_obj_add_flag(r2, LV_OBJ_FLAG_CLICKABLE);
    row_press_style(r2);
    lv_obj_add_event_cb(r2, set_autoscreen_cb, LV_EVENT_CLICKED, NULL);
    mk_label(r2, "自动息屏", 16, C_TEXT, 18, y_lbl);
    /* 当前值跟亮度/音量的数值同一列（右缘对齐），不再孤零零卡在 x=150 */
    ac_val = mk_label(r2, "关闭", 13, 0xC9C5BF, w - 58, y_val);
    {
        lv_obj_t *c = mk_label(r2, IC_CHEV, 0, 0x6B655C, w - 32, 11);
        lv_obj_set_style_text_font(c, ui_font_icon(20), 0);
    }

    y += 42 + 14;

    /* ---------- 背屏选项（两套桌面共享独立配置） ---------- */
    mk_group_label(body, y, "背屏选项");
    y += 16;
    struct secondary_config secondary_cfg;
    secondary_config_read(SECONDARY_CONFIG_PATH, &secondary_cfg);
    secondary_sw = mk_switch_row(body, y, w, "使用背屏", "小方屏 · 点击唤醒",
                                 secondary_cfg.enabled, secondary_switch_cb, 1, NULL);
    y += 54;
    lv_obj_t *secondary_row = mk_plate(body, MARGIN, y, w, 42, 0);
    lv_obj_add_flag(secondary_row, LV_OBJ_FLAG_CLICKABLE);
    row_press_style(secondary_row);
    lv_obj_add_event_cb(secondary_row, secondary_timeout_cb, LV_EVENT_CLICKED, NULL);
    mk_label(secondary_row, "背屏自动熄灭", 16, C_TEXT, 18, y_lbl);
    secondary_timeout_val = mk_label(secondary_row, ac_text_of(secondary_cfg.timeout), 13, 0xC9C5BF, w - 95, y_val);
    y += 56;

    /* ---------- 开发 ---------- */
    mk_group_label(body, y, "开发");
    y += 16;
    dbg_sw = mk_switch_row(body, y, w, "调试信息",
                           "右上角浮层显示实时 FPS 与 CPU 占用",
                           ui_debug_enabled(), dbg_row_cb, 1, NULL);
    y += 50 + 26;

    net_row_refresh();
    /* 旧的逐控件淡入 stagger 已移除：每帧全屏透明度混合在小核上掉帧，且页面秒开更跟手 */
}
/* flat slider look shared by brightness and volume */
static void style_slider(lv_obj_t *s)
{
    lv_obj_set_style_pad_ver(s, 11, LV_PART_MAIN);   /* 24px 对象里只留 2px 轨道 */
    lv_obj_set_style_radius(s, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_radius(s, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s, lv_color_hex(0x232019), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, lv_color_hex(C_ACCENT), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_pad_ver(s, 11, LV_PART_INDICATOR);   /* 指示条也只留 2px */
    lv_obj_set_style_bg_color(s, lv_color_hex(0xF2F0EC), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_KNOB);
    /* 方形细旋钮，别用默认的圆形大球（跟整体的直角语言冲突） */
    lv_obj_set_style_radius(s, LV_RADIUS_CIRCLE, LV_PART_KNOB);
    lv_obj_set_style_pad_all(s, 0, LV_PART_KNOB);
    lv_obj_set_style_width(s, 18, LV_PART_KNOB);
    lv_obj_set_style_height(s, 18, LV_PART_KNOB);
}

static void set_view(void)
{
    set_text(set_status, logic_wifi_status());
    sw_paint(wifi_sw, logic_wifi_radio());
    br_updating = 1;
    lv_slider_set_value(br_slider, logic_brightness_get(), LV_ANIM_OFF);
    br_update_label(logic_brightness_get());
    ac_update_label();
    secondary_refresh();
    br_updating = 0;

    int vol = logic_volume_get();
    lv_slider_set_value(vol_slider, vol, LV_ANIM_OFF);
    char vb[16];
    snprintf(vb, sizeof vb, "%d%%", vol);
    set_text(vol_val, vb);
}

/* -------------------------------- WiFi -------------------------------- */
static void wifi_view(void)
{
    int st = logic_wifi_state();
    set_text(scan_lbl, st == WIFI_SCANNING ? "扫描中..." : "扫描");
    set_text(wifi_status, logic_wifi_status());
    set_text(wifi_hint, st == WIFI_CONNECTING ? "连接中..." : "");

    unsigned v = logic_wifi_version();
    if (!need_view && v == seen_ver) return;
    need_view = 0;
    seen_ver = v;

    int n = logic_wifi_nets(shown, NET_ROWS);
    for (int i = 0; i < NET_ROWS; i++) {
        if (i < n) {
            char info[128];
            char saved[128];
            const char *q = shown[i].dbm > -55 ? "强" : shown[i].dbm > -70 ? "中" : "弱";
            int have = logic_wifi_psk(shown[i].ssid, saved, sizeof saved);
            snprintf(info, sizeof info, "%d dBm · %s · 信号%s%s",
                     shown[i].dbm, shown[i].sec, q, have ? " · 已保存" : "");
            lv_label_set_text(net_ssid[i], shown[i].ssid);
            lv_label_set_text(net_info[i], info);
            lv_obj_clear_flag(net_row[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(net_row[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (n == 0) lv_obj_clear_flag(net_empty, LV_OBJ_FLAG_HIDDEN);
    else        lv_obj_add_flag(net_empty, LV_OBJ_FLAG_HIDDEN);
}

static void wifi_back_cb(lv_event_t *e)  { (void)e; k_rev(); ui_show_settings(); }
static void wifi_scan_cb(lv_event_t *e)  { (void)e; logic_wifi_scan(); wifi_view(); }
static void wifi_off_cb(lv_event_t *e)   { (void)e; logic_wifi_off();  wifi_view(); }

static void net_row_long_cb(lv_event_t *e);   /* opens the details page, defined below */

static void net_row_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= NET_ROWS) return;
    {
        /* reuse a password we already saved for this network */
        char saved[128];
        if (shown[i].sec[0] == 0 || !strcmp(shown[i].sec, "OPEN")) {
            logic_wifi_connect(shown[i].ssid, "");
            ui_toast("正在连接…");
        } else if (logic_wifi_psk(shown[i].ssid, saved, sizeof saved) && saved[0]) {
            logic_wifi_connect(shown[i].ssid, saved);
            ui_toast("使用已保存的密码");
        } else {
            show_pw(shown[i].ssid, shown[i].sec);
        }
    }
}


static void build_wifi(void)
{
    scr_wifi = lv_obj_create(NULL);
    mk_screen_bg(scr_wifi);
    mk_topbar(scr_wifi, "无线网络", wifi_back_cb);
    wifi_status = mk_label(scr_wifi, "未连接", 19, 0x3DDC84, 272, 20);

    lv_obj_t *bs = mk_btn(scr_wifi, MARGIN, 60, 200, 52, C_ACCENT,
                          "扫描", 21, 0xF2F0EC, wifi_scan_cb, NULL);
    scan_lbl = lv_obj_get_child(bs, 0);
    lv_obj_t *off = mk_btn(scr_wifi, MARGIN + 216, 60, 200, 52, C_CARD,
                           "断开", 21, 0xF2F0EC, wifi_off_cb, NULL);
    lv_obj_set_style_bg_opa(off, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(off, 1, 0);
    lv_obj_set_style_border_color(off, lv_color_hex(0xF2F0EC), 0);
    lv_obj_set_style_border_opa(off, (lv_opa_t)C_LINE_OPA, 0);
    wifi_hint = mk_label(scr_wifi, "", 19, 0xFFD400, 472, 78);

    net_list = lv_obj_create(scr_wifi);
    lv_obj_set_pos(net_list, MARGIN, 124);
    lv_obj_set_size(net_list, SCR_W - MARGIN * 2, SCR_H - 124 - 14);
    lv_obj_set_style_bg_opa(net_list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(net_list, 0, 0);
    lv_obj_set_style_radius(net_list, 0, 0);
    lv_obj_set_style_pad_all(net_list, 0, 0);
    lv_obj_set_scroll_dir(net_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(net_list, LV_SCROLLBAR_MODE_AUTO);

    net_empty = mk_label(net_list, "正在搜索网络…", 19, 0x8C8880, 200, 96);

    for (int i = 0; i < NET_ROWS; i++) {
        lv_obj_t *r = mk_plate(net_list, 0, i * (NET_ROW_H + NET_ROW_GAP),
                               SCR_W - MARGIN * 2 - 22, NET_ROW_H, 14);
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        row_press_style(r);
        lv_obj_add_event_cb(r, net_row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_add_event_cb(r, net_row_long_cb, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)i);
        net_ssid[i] = mk_label(r, "", 20, C_TEXT, 16, 11);
        lv_obj_set_width(net_ssid[i], 280);          /* keep clear of the dBm column */
        lv_label_set_long_mode(net_ssid[i], LV_LABEL_LONG_DOT);
        net_info[i] = mk_label(r, "", 17, 0x8C8880, 300, 14);
        lv_obj_add_flag(r, LV_OBJ_FLAG_HIDDEN);
        net_row[i] = r;
    }
}

/* ------------------------------ password ------------------------------ */
static void pw_back_cb(lv_event_t *e) { (void)e; show_wifi_anim(1); }

static void pw_join(void)
{
    const char *pw = lv_textarea_get_text(pw_ta);
    size_t n = strlen(pw);
    int open = (strcmp(pw_sec, "OPEN") == 0);

    if (n == 0 && !open)   { ui_toast("请输入密码"); return; }
    if (n > 0 && !open && n < 8) { ui_toast("密码至少 8 位"); return; }
    logic_wifi_connect(pw_ssid, open ? "" : pw);
    show_wifi_anim(1);          /* back to the list */
}

static void pw_join_cb(lv_event_t *e) { (void)e; pw_join(); }

static void pw_kb_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_READY)       pw_join();
    else if (c == LV_EVENT_CANCEL) show_wifi_anim(1);
}

static void build_pw(void)
{
    scr_pw = lv_obj_create(NULL);
    mk_screen_bg(scr_pw);
    mk_topbar(scr_pw, "", pw_back_cb);
    pw_title = mk_label(scr_pw, "", 24, C_TEXT, MARGIN + 110, 17);

    pw_ta = lv_textarea_create(scr_pw);
    lv_obj_set_pos(pw_ta, MARGIN, 62);
    lv_obj_set_size(pw_ta, 420, 50);
    lv_textarea_set_one_line(pw_ta, true);
    lv_textarea_set_password_mode(pw_ta, true);
    lv_textarea_set_max_length(pw_ta, 63);
    lv_textarea_set_placeholder_text(pw_ta, "输入密码...");
    lv_obj_set_style_bg_color(pw_ta, lv_color_hex(C_CARD), 0);
    lv_obj_set_style_bg_opa(pw_ta, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(pw_ta, 1, 0);
    lv_obj_set_style_border_color(pw_ta, lv_color_hex(0xF2F0EC), 0);
    lv_obj_set_style_border_opa(pw_ta, LV_OPA_20, 0);
    lv_obj_set_style_radius(pw_ta, 0, 0);
    lv_obj_set_style_text_color(pw_ta, lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_text_font(pw_ta, ui_font(21), 0);
    lv_obj_set_style_pad_left(pw_ta, 14, 0);
    lv_obj_set_style_pad_ver(pw_ta, 8, 0);

    mk_btn(scr_pw, 460, 62, 232, 50, 0x2fbf71, "连接", 21, 0xF2F0EC, pw_join_cb, NULL);
    mk_label(scr_pw, "开放网络可直接连接；加密网络密码至少 8 位", 16, C_DIM, MARGIN, 124);

    pw_kb = lv_keyboard_create(scr_pw);
    lv_obj_set_size(pw_kb, SCR_W, 236);
    lv_obj_align(pw_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_textarea(pw_kb, pw_ta);
    lv_obj_add_event_cb(pw_kb, pw_kb_cb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(pw_kb, pw_kb_cb, LV_EVENT_CANCEL, NULL);

    lv_obj_set_style_bg_color(pw_kb, lv_color_hex(0x14120F), 0);
    lv_obj_set_style_bg_opa(pw_kb, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(pw_kb, 0, 0);
    lv_obj_set_style_pad_all(pw_kb, 5, 0);
    lv_obj_set_style_text_font(pw_kb, ui_font(20), 0);
    lv_obj_set_style_bg_color(pw_kb, lv_color_hex(C_KEY), LV_PART_ITEMS);
    lv_obj_set_style_bg_opa(pw_kb, LV_OPA_COVER, LV_PART_ITEMS);
    lv_obj_set_style_text_color(pw_kb, lv_color_hex(0xF2F0EC), LV_PART_ITEMS);
    lv_obj_set_style_radius(pw_kb, 0, LV_PART_ITEMS);
    lv_obj_set_style_border_width(pw_kb, 0, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(pw_kb, lv_color_hex(C_ACCENT), LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(pw_kb, lv_color_hex(0x232019), LV_PART_ITEMS | LV_STATE_CHECKED);
}

static void show_pw(const char *ssid, const char *sec)
{
    snprintf(pw_ssid, sizeof pw_ssid, "%s", ssid);
    snprintf(pw_sec, sizeof pw_sec, "%s", sec);
    char t[96];
    snprintf(t, sizeof t, "连接 %.48s", ssid);
    lv_label_set_text(pw_title, t);
    lv_textarea_set_text(pw_ta, "");
    lv_keyboard_set_textarea(pw_kb, pw_ta);
    cur = S_PW;
    k_nav(scr_pw);
}

/* ---------------------------- screen switching ---------------------------- */
void ui_show_home(void)
{
    cur = S_HOME;
    logic_wifi_status_refresh();     /* the header shows it: don't show a stale state */
    k_nav(ui_home_screen());
}

/* ---------------------------- network details ----------------------------
 * Android opens a details page on long press: name, signal, security,
 * frequency, IP, gateway, MAC, plus 连接 / 忘记 / 断开. */
static lv_obj_t *scr_netinfo, *ni_title, *ni_val[7];
static int ni_idx = -1;

static const char *ni_names[7] = {
    "名称", "信号", "安全性", "频率", "IP 地址", "网关", "MAC 地址"
};

static void ni_back_cb(lv_event_t *e) { (void)e; show_wifi_anim(1); }

static void ni_connect_cb(lv_event_t *e)
{
    (void)e;
    if (ni_idx < 0 || ni_idx >= NET_ROWS) return;
    char saved[128];
    if (shown[ni_idx].sec[0] == 0 || !strcmp(shown[ni_idx].sec, "OPEN")) {
        logic_wifi_connect(shown[ni_idx].ssid, "");
        ui_toast("正在连接…");
    } else if (logic_wifi_psk(shown[ni_idx].ssid, saved, sizeof saved) && saved[0]) {
        logic_wifi_connect(shown[ni_idx].ssid, saved);
        ui_toast("使用已保存的密码");
    } else {
        show_pw(shown[ni_idx].ssid, shown[ni_idx].sec);
    }
}

static void ni_forget_cb(lv_event_t *e)
{
    (void)e;
    if (ni_idx < 0 || ni_idx >= NET_ROWS) return;
    char saved[128];
    if (!logic_wifi_psk(shown[ni_idx].ssid, saved, sizeof saved)) {
        ui_toast("该网络没有保存密码");
        return;
    }
    logic_wifi_psk_forget(shown[ni_idx].ssid);
    ui_toast("已忘记该网络的密码");
    ni_val[1] = ni_val[1];              /* labels are refreshed on entry */
    set_text(ni_val[1], "");
    lv_label_set_text_fmt(ni_val[1], "%d dBm · 信号%s", shown[ni_idx].dbm,
                          shown[ni_idx].dbm > -55 ? "强" : shown[ni_idx].dbm > -70 ? "中" : "弱");
    lv_label_set_text(ni_val[6], "未保存");
}

static void ni_disconnect_cb(lv_event_t *e)
{
    (void)e;
    logic_wifi_off();
    ui_toast("已断开");
}

static void ni_build(void)
{
    scr_netinfo = lv_obj_create(NULL);
    mk_screen_bg(scr_netinfo);
    mk_topbar(scr_netinfo, "网络详情", ni_back_cb);
    ni_title = mk_label(scr_netinfo, "", 17, 0x8C8880, 300, 20);

    for (int i = 0; i < 7; i++) {
        int y = 58 + i * 34;
        mk_label(scr_netinfo, ni_names[i], 16, 0x8C8880, MARGIN + 6, y + 6);
        ni_val[i] = mk_label(scr_netinfo, "--", 16, C_TEXT, MARGIN + 130, y + 6);
        if (i < 6)
            mk_box(scr_netinfo, MARGIN, y + 32, SCR_W - MARGIN * 2, 1, 0xF2F0EC, (lv_opa_t)14, 0);
    }

    lv_obj_t *b1 = mk_btn(scr_netinfo, MARGIN, 316, 150, 52, C_ACCENT,
                          "连接", 20, 0xF2F0EC, ni_connect_cb, NULL);
    lv_obj_t *b2 = mk_btn(scr_netinfo, MARGIN + 162, 316, 150, 52, C_CARD,
                          "忘记密码", 20, 0xF2F0EC, ni_forget_cb, NULL);
    lv_obj_t *b3 = mk_btn(scr_netinfo, MARGIN + 324, 316, 150, 52, C_CARD,
                          "断开", 20, 0xF2F0EC, ni_disconnect_cb, NULL);
    lv_obj_t *outline[2] = { b2, b3 };
    for (int k = 0; k < 2; k++) {
        lv_obj_set_style_bg_opa(outline[k], LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(outline[k], 1, 0);
        lv_obj_set_style_border_color(outline[k], lv_color_hex(0xF2F0EC), 0);
        lv_obj_set_style_border_opa(outline[k], (lv_opa_t)C_LINE_OPA, 0);
    }
    (void)b1;
}

static void ni_paint(void)
{
    if (ni_idx < 0 || ni_idx >= NET_ROWS) return;
    char ip[64], gw[64], mac[32], freq[16], buf[160];
    logic_wifi_link_info(ip, sizeof ip, gw, sizeof gw, mac, sizeof mac, freq, sizeof freq);
    char saved[128];
    int have = logic_wifi_psk(shown[ni_idx].ssid, saved, sizeof saved);

    lv_label_set_text(ni_title, shown[ni_idx].ssid);
    lv_label_set_text(ni_val[0], shown[ni_idx].ssid);
    lv_label_set_text_fmt(ni_val[1], "%d dBm · 信号%s", shown[ni_idx].dbm,
                          shown[ni_idx].dbm > -55 ? "强" : shown[ni_idx].dbm > -70 ? "中" : "弱");
    lv_label_set_text(ni_val[2], shown[ni_idx].sec[0] ? shown[ni_idx].sec : "OPEN");
    if (freq[0]) snprintf(buf, sizeof buf, "%s MHz", freq);
    else         snprintf(buf, sizeof buf, "未连接");
    lv_label_set_text(ni_val[3], buf);
    lv_label_set_text(ni_val[4], ip[0] ? ip : "无（未连接）");
    lv_label_set_text(ni_val[5], gw[0] ? gw : "-");
    lv_label_set_text(ni_val[6], mac[0] ? mac : "-");
    (void)have;
}

static void ni_show(int i)
{
    ni_idx = i;
    ni_paint();
    k_nav(scr_netinfo);
}

static void net_row_long_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= NET_ROWS) return;
    ni_show(i);
}

void ui_show_settings(void)
{
    cur = S_SETTINGS;
    logic_wifi_status_refresh();
    set_view();
    k_nav(scr_set);
}

/* Called by the settings row "无线网络" (forward-declared above).
 * back = 1 when coming back from the password screen (reverse transition). */
static void show_wifi_anim(int back)
{
    if (!back) logic_wifi_scan();   /* 进去就自动扫描 */
    cur = S_WIFI;
    logic_wifi_status_refresh();
    need_view = 1;
    wifi_view();
    /* 页面切换统一走 kit 的 k_nav：内部有防重入，连发不会叠动画 */
    if (back) k_rev();
    k_nav(scr_wifi);
}

/* Picks up WiFi completion messages from logic and keeps the list in sync. */
static void tick_cb(lv_timer_t *t)
{
    (void)t;
    char msg[128];
    if (logic_take_event(msg, sizeof msg)) ui_toast(msg);
    if (cur == S_WIFI) wifi_view();
}

void ui_settings_init(void)
{
    build_settings();
    build_wifi();
    build_pw();
    ni_build();          /* 网络详情页 */
    lv_timer_create(tick_cb, 300, NULL);
}
