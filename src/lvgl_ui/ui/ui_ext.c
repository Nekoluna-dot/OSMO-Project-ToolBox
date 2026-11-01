/* 扩展页：屏幕与背光 / 长续航 / 剪贴板 / 无线热点
 *
 * 跟其它 ui_*.c 一样自带一套 builder（这个项目的既定风格：每个页面文件
 * 不共享 widget 层）。所有耗时动作都交给 logic_ext 异步跑，界面只读状态。
 *
 * 另外这里还负责**息屏画黑**：主屏是 AMOLED，背光写 0 会被硬件钳到最低亮
 * （实测，见 device/screen.sh 文件头），所以"真的黑掉"必须由界面把整屏画
 * 成纯黑 —— 就是下面 overlay 那几行。
 */
#include "ui.h"
#include "logic.h"
#include "logic_ext.h"
#include "ui_font.h"
#include "kit/kit.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SCR_W    712
#define SCR_H    400
#define MARGIN   18
#define TOP_H    70

#define C_BG     0x000000
#define C_TEXT   0xF2F0EC
#define C_DIM    0x8C8880
#define C_ACCENT K_ACCENT
#define C_LINE   0x232019

static lv_obj_t *scr_disp, *scr_ll, *scr_clip, *scr_hs, *scr_inp;
static lv_obj_t *overlay;
static lv_timer_t *tick;

/* 显示页 */
static lv_obj_t *slv_main, *slv_sub, *lbl_main, *lbl_sub, *lbl_sub_state;
/* 长续航 */
static lv_obj_t *sw_ll, *lbl_ll_state, *lbl_ll_detail;
/* 剪贴板 */
static lv_obj_t *clip_list, *lbl_clip_n;
/* 热点 */
static lv_obj_t *sw_hs, *lbl_hs_state, *lbl_hs_ssid, *lbl_hs_pass, *lbl_hs_cli;

/* 通用输入页 */
enum { INP_HS_SSID, INP_HS_PASS };
static int inp_kind;
static lv_obj_t *inp_ta, *inp_kb, *inp_title;

static void back_tools_cb(lv_event_t *e);
static void build_clip(void);

/* ------------------------------ builders ------------------------------ */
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
    lv_obj_clear_flag(b, LV_OBJ_FLAG_CLICKABLE);
    return b;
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

static void set_text(lv_obj_t *l, const char *txt)
{
    const char *old = lv_label_get_text(l);
    if (old && strcmp(old, txt) == 0) return;
    lv_label_set_text(l, txt);
}

static lv_obj_t *mk_pill(lv_obj_t *p, int x, int y, int w, const char *txt,
                         lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = mk_box(p, x, y, w, 36, C_BG, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(b, K_R_SM, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(0xF2F0EC), 0);
    lv_obj_set_style_border_opa(b, (lv_opa_t)C_LINE, 0);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(b, lv_color_hex(0xF2F0EC), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(b, (lv_opa_t)18, LV_STATE_PRESSED);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, ui_font(18), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(0xCFCBC4), 0);
    lv_obj_center(l);
    return b;
}

/* header 统一走 kit（跟首页/设置/工具同一套） */
static lv_obj_t *mk_screen(lv_obj_t **scr, const char *title, const char *right_txt,
                           lv_event_cb_t right_cb)
{
    lv_obj_t *act = NULL;
    *scr = k_screen(title, back_tools_cb, right_txt, right_cb, &act);
    return act;
}

static lv_obj_t *mk_scroll(lv_obj_t *scr)
{
    lv_obj_t *l = lv_obj_create(scr);
    lv_obj_set_pos(l, MARGIN, TOP_H);
    lv_obj_set_size(l, SCR_W - MARGIN * 2, SCR_H - TOP_H - 8);
    lv_obj_set_style_bg_opa(l, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(l, 0, 0);
    lv_obj_set_style_radius(l, 0, 0);
    lv_obj_set_style_pad_all(l, 0, 0);
    lv_obj_set_scroll_dir(l, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(l, LV_SCROLLBAR_MODE_AUTO);
    return l;
}

/* 细长滑条：不用 LVGL 默认的圆角粗条，保持整体的方角仪表风 */
static lv_obj_t *mk_slider(lv_obj_t *p, int x, int y, int w, int max,
                           lv_event_cb_t cb)
{
    lv_obj_t *s = lv_slider_create(p);
    lv_obj_set_pos(s, x, y);
    lv_obj_set_size(s, w, 10);
    lv_slider_set_range(s, 0, max);
    lv_obj_set_style_radius(s, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_radius(s, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_radius(s, LV_RADIUS_CIRCLE, LV_PART_KNOB);
    lv_obj_set_style_bg_color(s, lv_color_hex(0x1A1712), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s, (lv_opa_t)255, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, lv_color_hex(C_ACCENT), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s, lv_color_hex(C_TEXT), LV_PART_KNOB);
    lv_obj_set_style_pad_all(s, 0, LV_PART_KNOB);
    lv_obj_set_style_radius(s, LV_RADIUS_CIRCLE, LV_PART_KNOB);
    lv_obj_set_style_width(s, 16, LV_PART_KNOB);
    lv_obj_set_style_height(s, 16, LV_PART_KNOB);
    if (cb) lv_obj_add_event_cb(s, cb, LV_EVENT_RELEASED, NULL);
    return s;
}

static lv_obj_t *mk_switch(lv_obj_t *p, int x, int y, lv_event_cb_t cb)
{
    lv_obj_t *s = lv_switch_create(p);
    lv_obj_set_pos(s, x, y);
    lv_obj_set_size(s, 72, 34);
    lv_obj_set_style_radius(s, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_radius(s, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_radius(s, LV_RADIUS_CIRCLE, LV_PART_KNOB);
    lv_obj_set_style_bg_color(s, lv_color_hex(0x1A1712), LV_PART_MAIN);
    /* ★ 两处都要显式给色：主题对 CHECKED 状态另有一套样式，比 DEFAULT 更具体，
     *   只设 DEFAULT 会让"开"变成主题默认的蓝色，跟整体琥珀色不搭。 */
    lv_obj_set_style_bg_color(s, lv_color_hex(K_GREEN), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s, lv_color_hex(K_GREEN), LV_PART_INDICATOR | LV_STATE_CHECKED);
    /* 指示条（"开着"那半条）的透明度必须**按状态**给：无条件设 255 会让
     *   开关在关闭状态也显示成琥珀色 —— 看上去永远是"开"。 */
    lv_obj_set_style_bg_opa(s, LV_OPA_TRANSP, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s, (lv_opa_t)255, LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(s, lv_color_hex(C_TEXT), LV_PART_KNOB);
    lv_obj_set_style_bg_color(s, lv_color_hex(0xF2F0EC), LV_PART_KNOB | LV_STATE_CHECKED);
    if (cb) lv_obj_add_event_cb(s, cb, LV_EVENT_VALUE_CHANGED, NULL);
    return s;
}

/* ------------------------------ 屏幕与背光 ------------------------------ */
static void main_slider_cb(lv_event_t *e)
{
    (void)e;
    int v = (int)lv_slider_get_value(slv_main);
    logic_ext_main_set(v);
    char b[24];
    snprintf(b, sizeof b, "%d / 255", v);
    set_text(lbl_main, b);
    if (v > 0 && logic_screen_is_off()) logic_screen_on();
}

static void sub_slider_cb(lv_event_t *e)
{
    (void)e;
    int v = (int)lv_slider_get_value(slv_sub);
    logic_ext_sub_set(v);
    char b[24];
    snprintf(b, sizeof b, "%d / 255", v);
    set_text(lbl_sub, b);
    set_text(lbl_sub_state, v > 0 ? "亮" : "灭");
}

static void sub_toggle_cb(lv_event_t *e)
{
    int on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    logic_ext_sub_set(on ? 153 : 0);
    lv_slider_set_value(slv_sub, on ? 153 : 0, LV_ANIM_OFF);
    char b[24];
    snprintf(b, sizeof b, "%d / 255", on ? 153 : 0);
    set_text(lbl_sub, b);
    set_text(lbl_sub_state, on ? "亮" : "灭");
}

static void screenoff_cb(lv_event_t *e) { (void)e; logic_screen_off(); }

static void sub_full_cb(lv_event_t *e)
{
    (void)e;
    logic_ext_sub_set(255);
    lv_slider_set_value(slv_sub, 255, LV_ANIM_OFF);
    set_text(lbl_sub, "255 / 255");
    set_text(lbl_sub_state, "亮");
}

static void build_disp(void)
{
    mk_screen(&scr_disp, "屏幕与背光", NULL, NULL);

    /* 内容从 header 细线下方 12px 起，行与行留足空隙 */
    mk_label(scr_disp, "主屏亮度", 17, C_DIM, MARGIN, 78);
    lbl_main = mk_label(scr_disp, "—", 17, C_TEXT, 200, 78);
    slv_main = mk_slider(scr_disp, MARGIN, 108, SCR_W - MARGIN * 2, 255, main_slider_cb);

    mk_label(scr_disp, "副屏亮度", 17, C_DIM, MARGIN, 148);
    lbl_sub = mk_label(scr_disp, "—", 17, C_TEXT, 200, 148);
    /* "亮/灭"状态与数值同轴线（17px 与 15px 字体行盒差值补齐） */
    lbl_sub_state = mk_label(scr_disp, "—", 15, C_DIM, 320,
                             148 + (lv_font_get_line_height(ui_font(17)) -
                                    lv_font_get_line_height(ui_font(15))) / 2);
    slv_sub = mk_slider(scr_disp, MARGIN, 178, SCR_W - MARGIN * 2 - 110, 255, sub_slider_cb);
    lv_obj_t *subsw = mk_switch(scr_disp, SCR_W - MARGIN - 84, 164, sub_toggle_cb);
    if (logic_ext_sub_on()) lv_obj_add_state(subsw, LV_STATE_CHECKED);   /* 初始状态跟着实际亮度 */

    mk_pill(scr_disp, MARGIN, 222, 130, "立即息屏", screenoff_cb, NULL);
    mk_pill(scr_disp, MARGIN + 142, 222, 130, "副屏全亮", sub_full_cb, NULL);

    mk_label(scr_disp, "主屏是 AMOLED：背光写 0 会被硬件钳在最低亮，",         14, 0x6B655C, MARGIN, 284);
    mk_label(scr_disp, "真正黑屏由界面把整屏画成纯黑（30s 自动息屏已这样做）。", 14, 0x6B655C, MARGIN, 306);
    mk_label(scr_disp, "副屏 342x342 独立背光；两块屏的节点映射可用",          14, 0x6B655C, MARGIN, 330);
    mk_label(scr_disp, "screen.sh test / setmap 现场标定。",                    14, 0x6B655C, MARGIN, 352);
}

/* ------------------------------ 长续航 ------------------------------ */
static void ll_switch_cb(lv_event_t *e)
{
    int on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    logic_ext_longlife_set(on);
    set_text(lbl_ll_state, on ? "已开启" : "已关闭");
    if (on) ui_toast("长续航已开：亮度调低 · 副屏关闭 · 省电模式");
    else    ui_toast("已恢复：亮度 / 副屏 / 调频器");
}

static void build_ll(void)
{
    mk_screen(&scr_ll, "长续航模式", NULL, NULL);
    mk_label(scr_ll, "开关", 20, C_TEXT, MARGIN, 84);
    sw_ll = mk_switch(scr_ll, SCR_W - MARGIN - 84, 78, ll_switch_cb);
    lbl_ll_state = mk_label(scr_ll, "—", 17, C_ACCENT, MARGIN, 130);
    lbl_ll_detail = mk_label(scr_ll, "", 15, C_DIM, MARGIN, 170);
    lv_label_set_long_mode(lbl_ll_detail, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(lbl_ll_detail, SCR_W - MARGIN * 2);

    mk_label(scr_ll, "开启后一次性做四件事：",                        15, 0x6B655C, MARGIN, 250);
    mk_label(scr_ll, "① 主屏亮度 -> 60/255    ② 副屏背光 -> 0",        15, 0x6B655C, MARGIN, 276);
    mk_label(scr_ll, "③ 三个核簇切到省电模式",                    15, 0x6B655C, MARGIN, 300);
    mk_label(scr_ll, "④ 停掉热点与无线文件服务",          15, 0x6B655C, MARGIN, 324);
    mk_label(scr_ll, "关闭时按开之前记录的原值逐项还原。",              15, 0x6B655C, MARGIN, 352);
}

/* ------------------------------ 剪贴板 ------------------------------ */
static void clip_row_cb(lv_event_t *e)
{
    int n = (int)(intptr_t)lv_event_get_user_data(e);
    logic_ext_clip_take(n);
    char b[64];
    snprintf(b, sizeof b, "已取第 %d 条 -> /tmp/clip.txt", n);
    ui_toast(b);
}

static void clip_clear_cb(lv_event_t *e)
{
    (void)e;
    logic_ext_clip_clear();
    lv_obj_clean(clip_list);
    set_text(lbl_clip_n, "0 条");
    ui_toast("已清空");
}

static void build_clip_screen(void)
{
    lv_obj_t *right = mk_screen(&scr_clip, "剪贴板历史", "清空", clip_clear_cb);
    (void)right;
    lbl_clip_n = mk_label(scr_clip, "0 条", 15, C_DIM, 430, 22);
    clip_list = mk_scroll(scr_clip);
}

static void refresh_clip(void)
{
    if (!clip_list) return;
    lv_obj_clean(clip_list);
    char buf[EXT_CLIP_MAX * 340];
    int n = logic_ext_clip_list(buf, sizeof buf);
    char h[32];
    snprintf(h, sizeof h, "%d 条", n);
    set_text(lbl_clip_n, h);

    int y = 2;
    char *p = buf;
    while (p && *p) {
        char *nl = strchr(p, '\n');
        if (nl) *nl = 0;
        char *bar = strchr(p, '|');
        if (bar) {
            int idx = atoi(p);
            lv_obj_t *r = mk_box(clip_list, 0, y, SCR_W - MARGIN * 2 - 8, 44, C_BG, LV_OPA_TRANSP, 0);
            lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(r, clip_row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)idx);
            lv_obj_set_style_bg_color(r, lv_color_hex(0xF2F0EC), LV_STATE_PRESSED);
            lv_obj_set_style_bg_opa(r, (lv_opa_t)14, LV_STATE_PRESSED);
            char num[8];
            snprintf(num, sizeof num, "%02d", idx);
            mk_label(r, num, 14, C_ACCENT, 6, 12);
            lv_obj_t *t = mk_label(r, bar + 1, 15, C_TEXT, 40, 11);
            lv_label_set_long_mode(t, LV_LABEL_LONG_CLIP);
            lv_obj_set_width(t, SCR_W - MARGIN * 2 - 90);
            mk_box(clip_list, 8, y + 45, SCR_W - MARGIN * 2 - 22, 1, 0xF2F0EC, (lv_opa_t)C_LINE, 0);
            y += 47;
        }
        p = nl ? nl + 1 : NULL;
    }
    if (!n) mk_label(clip_list, "还没有记录：AI 回答、系统信息可以存进来", 16, C_DIM, 8, 12);
}

/* ------------------------------ 热点 ------------------------------ */
static void hs_switch_cb(lv_event_t *e)
{
    int on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    logic_ext_hs_set(on);
    set_text(lbl_hs_state, on ? "正在开启…" : "正在关闭…");
    ui_toast(on ? "热点开启中（会断开当前 WiFi）" : "热点关闭中");
}

static void hs_rand_cb(lv_event_t *e) { (void)e; logic_ext_hs_rand(); ui_toast("已换随机密码"); }

static void hs_ssid_cb(lv_event_t *e)
{
    (void)e;
    inp_kind = INP_HS_SSID;
    set_text(inp_title, "热点名称");
    lv_textarea_set_text(inp_ta, "");
    lv_scr_load(scr_inp);
    lv_event_send(inp_ta, LV_EVENT_FOCUSED, NULL);
}

static void build_hs(void)
{
    mk_screen(&scr_hs, "无线热点", NULL, NULL);
    mk_label(scr_hs, "热点", 20, C_TEXT, MARGIN, 84);
    sw_hs = mk_switch(scr_hs, SCR_W - MARGIN - 84, 78, hs_switch_cb);
    lbl_hs_state = mk_label(scr_hs, "—", 17, C_ACCENT, MARGIN, 130);

    mk_label(scr_hs, "名称", 15, C_DIM, MARGIN, 172);
    lbl_hs_ssid = mk_label(scr_hs, "—", 16, C_TEXT, MARGIN + 80, 171);
    mk_label(scr_hs, "密码", 15, C_DIM, MARGIN, 202);
    lbl_hs_pass = mk_label(scr_hs, "—", 16, C_TEXT, MARGIN + 80, 201);
    mk_label(scr_hs, "已连", 15, C_DIM, MARGIN, 232);
    lbl_hs_cli = mk_label(scr_hs, "—", 16, C_TEXT, MARGIN + 80, 231);

    mk_pill(scr_hs, MARGIN, 268, 96, "换密码", hs_rand_cb, NULL);
    mk_pill(scr_hs, MARGIN + 108, 268, 110, "改名称", hs_ssid_cb, NULL);

    mk_label(scr_hs, "手机连上后浏览器打开 http://192.168.50.1:8899/ 取文件", 14, 0x6B655C, MARGIN, 322);
    mk_label(scr_hs, "（需先开无线文件服务）。热点开着时连不上路由器。",   14, 0x6B655C, MARGIN, 344);
}

/* ------------------------------ 通用输入页 ------------------------------ */
static void inp_kb_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_READY || code == LV_EVENT_CANCEL) {
        if (code == LV_EVENT_READY) {
            const char *v = lv_textarea_get_text(inp_ta);
            switch (inp_kind) {
            case INP_HS_SSID: logic_ext_hs_set_ssid(v); ui_toast("热点名称已保存"); break;
            case INP_HS_PASS:
                if (strlen(v) < 8) { ui_toast("密码至少 8 位"); break; }
                logic_ext_hs_set_pass(v); ui_toast("密码已保存"); break;
            default: break;
            }
        }
        lv_scr_load(scr_hs);
    }
}

static void build_inp(void)
{
    scr_inp = lv_obj_create(NULL);
    lv_obj_remove_style_all(scr_inp);
    lv_obj_set_style_bg_color(scr_inp, lv_color_hex(C_BG), 0);
    lv_obj_set_style_bg_opa(scr_inp, LV_OPA_COVER, 0);
    inp_title = mk_label(scr_inp, "输入", 22, C_TEXT, MARGIN, 16);

    inp_ta = lv_textarea_create(scr_inp);
    lv_obj_set_pos(inp_ta, MARGIN, 54);
    lv_obj_set_size(inp_ta, SCR_W - MARGIN * 2, 52);
    lv_textarea_set_one_line(inp_ta, true);
    lv_obj_set_style_radius(inp_ta, 0, 0);
    lv_obj_set_style_bg_color(inp_ta, lv_color_hex(0x14120F), 0);
    lv_obj_set_style_border_color(inp_ta, lv_color_hex(C_LINE), 0);
    lv_obj_set_style_border_width(inp_ta, 1, 0);
    lv_obj_set_style_text_color(inp_ta, lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_text_font(inp_ta, ui_font(18), 0);
    lv_obj_set_style_bg_color(inp_ta, lv_color_hex(C_ACCENT), LV_PART_CURSOR);

    inp_kb = lv_keyboard_create(scr_inp);
    lv_obj_set_size(inp_kb, SCR_W, 262);
    lv_obj_align(inp_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(inp_kb, lv_color_hex(0x14120F), 0);
    lv_obj_set_style_border_width(inp_kb, 0, 0);
    lv_obj_set_style_radius(inp_kb, 0, 0);
    lv_keyboard_set_textarea(inp_kb, inp_ta);
    lv_obj_add_event_cb(inp_kb, inp_kb_cb, LV_EVENT_ALL, NULL);
}

/* ------------------------------ 定时刷新 ------------------------------ */
static void refresh_disp(void)
{
    int m = logic_ext_main_bright();
    int s = logic_ext_sub_bright();
    char b[24];
    if (m >= 0 && !lv_obj_has_state(slv_main, LV_STATE_PRESSED)) {
        lv_slider_set_value(slv_main, m, LV_ANIM_OFF);
        snprintf(b, sizeof b, "%d / 255", m);
        set_text(lbl_main, b);
    }
    if (s >= 0 && !lv_obj_has_state(slv_sub, LV_STATE_PRESSED)) {
        lv_slider_set_value(slv_sub, s, LV_ANIM_OFF);
        snprintf(b, sizeof b, "%d / 255", s);
        set_text(lbl_sub, b);
        set_text(lbl_sub_state, s > 0 ? "亮" : "灭");
    }
}

static void refresh_ll(void)
{
    int on = logic_ext_longlife();
    if (on && !lv_obj_has_state(sw_ll, LV_STATE_CHECKED)) lv_obj_add_state(sw_ll, LV_STATE_CHECKED);
    if (!on && lv_obj_has_state(sw_ll, LV_STATE_CHECKED)) lv_obj_clear_state(sw_ll, LV_STATE_CHECKED);
    set_text(lbl_ll_state, on ? "已开启" : "已关闭");
    char b[128];
    snprintf(b, sizeof b, "主屏 %d · 副屏 %d", logic_ext_main_bright(), logic_ext_sub_bright());
    set_text(lbl_ll_detail, b);
}

static void refresh_hs(void)
{
    int on = logic_ext_hs_on();
    if (on && !lv_obj_has_state(sw_hs, LV_STATE_CHECKED)) lv_obj_add_state(sw_hs, LV_STATE_CHECKED);
    if (!on && lv_obj_has_state(sw_hs, LV_STATE_CHECKED)) lv_obj_clear_state(sw_hs, LV_STATE_CHECKED);
    char ssid[64] = "—", pass[64] = "—";
    int cli = 0;
    logic_ext_hs_info(ssid, sizeof ssid, pass, sizeof pass, &cli);
    set_text(lbl_hs_state, on ? "已开启（AP 模式）" : "未开启");
    set_text(lbl_hs_ssid, ssid);
    set_text(lbl_hs_pass, pass);
    char b[24];
    snprintf(b, sizeof b, "%d 台", cli);
    set_text(lbl_hs_cli, b);
}

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    lv_obj_t *act = lv_scr_act();
    if (act == scr_disp)      refresh_disp();
    else if (act == scr_ll)   refresh_ll();
    else if (act == scr_hs)   refresh_hs();
}

/* ------------------------------ 息屏画黑 ------------------------------ */
/* AMOLED 上纯黑 = 不发光，所以背光被钳住时这一层才是真正让屏黑掉的东西 */
void ui_ext_poll(void)
{
    if (!overlay) return;
    int off = logic_screen_is_off();
    int hidden = lv_obj_has_flag(overlay, LV_OBJ_FLAG_HIDDEN);
    if (off && hidden)        lv_obj_clear_flag(overlay, LV_OBJ_FLAG_HIDDEN);
    else if (!off && !hidden) lv_obj_add_flag(overlay, LV_OBJ_FLAG_HIDDEN);
}

/* ------------------------------ 入口 ------------------------------ */
static void back_tools_cb(lv_event_t *e) { (void)e; ui_show_tools(); }

void ui_ext_init(void)
{
    build_disp();
    build_ll();
    build_clip_screen();
    build_hs();
    build_inp();

    /* 息屏遮罩：整屏纯黑，常驻 top layer，默认隐藏 */
    overlay = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(overlay);
    lv_obj_set_pos(overlay, 0, 0);
    lv_obj_set_size(overlay, SCR_W, SCR_H);
    lv_obj_set_style_bg_color(overlay, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(overlay, LV_OPA_COVER, 0);
    lv_obj_clear_flag(overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(overlay, LV_OBJ_FLAG_HIDDEN);

    tick = lv_timer_create(tick_cb, 700, NULL);
    (void)tick;
}

void ui_show_disp(void)     { refresh_disp(); lv_scr_load(scr_disp); }
void ui_show_longlife(void) { refresh_ll();   lv_scr_load(scr_ll); }
void ui_show_clip(void)     { refresh_clip(); lv_scr_load(scr_clip); }
void ui_show_hotspot(void)  { refresh_hs();   lv_scr_load(scr_hs); }
