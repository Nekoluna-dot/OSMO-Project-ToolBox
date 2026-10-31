/* 更多 screen: the last home card opens this, and it holds 雷达 (RID scanner)
 * and AI.  The AI side is an OpenAI-compatible chat:
 *
 *   - settings (base URL / key / model / thinking effort / streaming) live in
 *     $SC/desktop-settings.cfg and are handled by logic.c
 *   - the request itself is done by device/ai-chat.sh -> device/ai-chat.py, which
 *     writes the answer into /tmp/ai.out as it streams; this screen polls that
 *     file and shows the text grow (no blocking call anywhere in the UI thread)
 */
#include "lvgl.h"
#include "ui.h"
#include "logic.h"
#include "logic_ext.h"
#include "ui_font.h"
#include "kit/kit.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define SCR_W    712
#define SCR_H    400
#define MARGIN   18
#define TOP_H    58

#define C_BG     0x000000
#define C_TEXT   0xF2F0EC
#define C_DIM    0x8C8880
#define C_ACCENT K_ACCENT
#define C_CARD   0x14120F
#define C_LINE   0x232019

#define CONV_MAX 4096

static lv_obj_t *scr_more, *scr_ai, *scr_aicfg, *scr_aiin;
static lv_obj_t *more_net_val;
static lv_obj_t *ai_log, *ai_log_box, *ai_status, *ai_input, *ai_kb, *ai_send;
static lv_obj_t *cfg_val[5];
static lv_obj_t *in_title, *in_ta, *kb_in;

static char conv[CONV_MAX];          /* finished part of the conversation */
static int  ai_waiting;
static lv_timer_t *ai_timer;
static int  ai_in_field;             /* which config string the text screen edits */
static void cfg_refresh(void);       /* defined with the settings screen below */

enum { F_BASE, F_KEY, F_MODEL };

/* ------------------------------ helpers ------------------------------ */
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

static lv_obj_t *mk_pill(lv_obj_t *p, int x, int y, int w, const char *txt, lv_event_cb_t cb)
{
    lv_obj_t *b = mk_box(p, x, y, w, 36, C_BG, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(0xF2F0EC), 0);
    lv_obj_set_style_border_opa(b, (lv_opa_t)C_LINE, 0);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(b, lv_color_hex(0xF2F0EC), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(b, (lv_opa_t)18, LV_STATE_PRESSED);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, ui_font(17), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(0xCFCBC4), 0);
    lv_obj_center(l);
    return b;
}

/* 把当前对话整段存进剪贴板历史（ui_ext.c 的「剪贴板历史」页可取用/导出） */
static void ai_copy_cb(lv_event_t *e)
{
    (void)e;
    const char *t = ai_log ? lv_label_get_text(ai_log) : NULL;
    if (!t || !*t) { ui_toast("还没有回答"); return; }
    logic_ext_clip_set(t);
    ui_toast("已存到剪贴板历史");
}

static lv_obj_t *mk_screen(const char *title, lv_event_cb_t back)
{
    lv_obj_t *s = lv_obj_create(NULL);
    lv_obj_remove_style_all(s);
    lv_obj_set_style_bg_color(s, lv_color_hex(C_BG), 0);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
    mk_pill(s, MARGIN, 12, 92, "< 返回", back);
    mk_label(s, title, 24, C_TEXT, MARGIN + 106, 16);
    return s;
}

static int read_file(const char *path, char *buf, size_t n)
{
    FILE *f = fopen(path, "r");
    if (!f) { buf[0] = 0; return 0; }
    size_t r = fread(buf, 1, n - 1, f);
    buf[r] = 0;
    fclose(f);
    return (int)r;
}

/* ============================== 更多 menu ============================== */
static void more_back_cb(lv_event_t *e) { (void)e; ui_show_home(); }
static void more_rid_cb(lv_event_t *e)  { (void)e; logic_rid_open(); }
static void more_ai_cb(lv_event_t *e)   { (void)e; ui_show_ai(); }

/* a flat row: solid card + label + a chevron on the right */
static lv_obj_t *mk_row(lv_obj_t *p, int y, const char *txt, const char *sub, lv_event_cb_t cb)
{
    lv_obj_t *r = mk_box(p, MARGIN, y, SCR_W - MARGIN * 2, 62, C_CARD, LV_OPA_COVER, 0);
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(r, lv_color_hex(0xF2F0EC), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(r, (lv_opa_t)14, LV_STATE_PRESSED);
    if (cb) lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(r);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, ui_font(21), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(C_TEXT), 0);
    lv_obj_set_pos(l, 18, sub ? 10 : 18);
    if (sub) {
        lv_obj_t *s = lv_label_create(r);
        lv_label_set_text(s, sub);
        lv_obj_set_style_text_font(s, ui_font(14), 0);
        lv_obj_set_style_text_color(s, lv_color_hex(C_DIM), 0);
        lv_obj_set_pos(s, 18, 36);
    }
    lv_obj_t *arrow = lv_label_create(r);
    lv_label_set_text(arrow, ">");
    lv_obj_set_style_text_font(arrow, ui_font(20), 0);
    lv_obj_set_style_text_color(arrow, lv_color_hex(0x565149), 0);
    lv_obj_align(arrow, LV_ALIGN_RIGHT_MID, -18, 0);
    return r;
}

/* ============================== AI config ============================== */
static void ai_back_cb(lv_event_t *e)   { (void)e; ui_show_more(); }
static void aicfg_back_cb(lv_event_t *e){ (void)e; ui_show_ai(); }
/* the 设置 pill on the chat screen must OPEN the settings, not "go back" */
static void ai_open_cfg_cb(lv_event_t *e)
{
    (void)e;
    cfg_refresh();
    lv_scr_load_anim(scr_aicfg, LV_SCR_LOAD_ANIM_MOVE_LEFT, 220, 0, false);
}

static const char *effort_name(int e)
{
    switch (e) {
    case AI_EFFORT_OFF:  return "关闭";
    case AI_EFFORT_LOW:  return "低";
    case AI_EFFORT_MED:  return "中";
    default:             return "高";
    }
}

static void cfg_refresh(void)
{
    char b[AI_BASE_MAX], k[AI_KEY_MAX], m[AI_MODEL_MAX];
    logic_ai_get_base(b, sizeof b);
    logic_ai_get_key(k, sizeof k);
    logic_ai_get_model(m, sizeof m);
    set_text(cfg_val[0], b[0] ? b : "未设置");
    if (k[0]) {
        char mk[24];
        size_t n = strlen(k);
        snprintf(mk, sizeof mk, "已设置 (%.*s...)", n > 4 ? 4 : 0, k);
        set_text(cfg_val[1], mk);
    } else {
        set_text(cfg_val[1], "未设置");
    }
    set_text(cfg_val[2], m[0] ? m : "未设置");
    set_text(cfg_val[3], effort_name(logic_ai_effort()));
    set_text(cfg_val[4], logic_ai_stream() ? "开" : "关");
}

/* ---- text entry screen (base URL / key / model) ---- */
static void aiin_back_cb(lv_event_t *e) { (void)e; ui_show_ai(); }

static void aiin_ok(void)
{
    const char *v = lv_textarea_get_text(in_ta);
    if (ai_in_field == F_BASE)       logic_ai_set_base(v);
    else if (ai_in_field == F_KEY)   logic_ai_set_key(v);
    else                             logic_ai_set_model(v);
    cfg_refresh();
    ui_show_ai();
}

static void aiin_ok_cb(lv_event_t *e) { (void)e; aiin_ok(); }
static void aiin_kb_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_READY)       aiin_ok();
    else if (c == LV_EVENT_CANCEL) ui_show_ai();
}

static void show_aiin(int field)
{
    ai_in_field = field;
    const char *t = field == F_BASE ? "接口地址" : field == F_KEY ? "接口密钥" : "模型";
    char cur[AI_BASE_MAX];
    if (field == F_BASE)       logic_ai_get_base(cur, sizeof cur);
    else if (field == F_KEY)   logic_ai_get_key(cur, sizeof cur);
    else                       logic_ai_get_model(cur, sizeof cur);
    lv_label_set_text(in_title, t);
    lv_textarea_set_text(in_ta, cur);
    lv_keyboard_set_textarea(kb_in, in_ta);
    lv_scr_load_anim(scr_aiin, LV_SCR_LOAD_ANIM_MOVE_LEFT, 220, 0, false);
}

static void cfg_row_base_cb(lv_event_t *e)  { (void)e; show_aiin(F_BASE); }
static void cfg_row_key_cb(lv_event_t *e)   { (void)e; show_aiin(F_KEY); }
static void cfg_row_effort_cb(lv_event_t *e)
{
    (void)e;
    int n = (logic_ai_effort() + 1) % 4;
    logic_ai_set_effort(n);
    cfg_refresh();
}
static void cfg_row_stream_cb(lv_event_t *e)
{
    (void)e;
    logic_ai_set_stream(!logic_ai_stream());
    cfg_refresh();
}
static void cfg_row_import_cb(lv_event_t *e)
{
    (void)e;
    logic_ai_import_json();
    cfg_refresh();
    ui_toast("已从 api.json 导入");
}

/* one config row with a right-aligned value label */
static lv_obj_t *mk_cfg_row(lv_obj_t *p, int y, const char *txt, lv_event_cb_t cb)
{
    lv_obj_t *r = mk_box(p, MARGIN, y, SCR_W - MARGIN * 2, 44, C_CARD, LV_OPA_COVER, 0);
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(r, lv_color_hex(0xF2F0EC), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(r, (lv_opa_t)14, LV_STATE_PRESSED);
    lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(r);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, ui_font(19), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(C_TEXT), 0);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 16, 0);
    lv_obj_t *v = lv_label_create(r);
    lv_label_set_text(v, "-");
    lv_obj_set_style_text_font(v, ui_font(16), 0);
    lv_obj_set_style_text_color(v, lv_color_hex(C_ACCENT), 0);
    lv_obj_align(v, LV_ALIGN_RIGHT_MID, -16, 0);
    lv_obj_set_width(v, 380);
    lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, 0);
    return v;
}

/* ========================== model picker ==========================
 * 「模型」这一行不直接打字，而是从 API 的 /models 拉一份列表来选（也可以手动输入）。 */
#define AIM_MAX 64
static lv_obj_t *scr_aimodels, *aim_list, *aim_status;
static lv_timer_t *aim_timer;
static int  aim_waiting;
static char aim_ids[AIM_MAX][AI_MODEL_MAX];
static int  aim_n;

static void model_pick_cb(lv_event_t *e);
static void models_rebuild(void);

/* The rows live inside a scrollable container, which swallows the press before
 * the child sees it.  Handle the click on the container itself and work out the
 * row from the touch position (this also stays correct while scrolled). */
static void aim_list_cb(lv_event_t *e)
{
    (void)e;
    lv_indev_t *indev = lv_indev_get_act();
    if (!indev) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    lv_area_t a;
    lv_obj_get_coords(aim_list, &a);
    int y = p.y - a.y1 + lv_obj_get_scroll_y(aim_list);
    int idx = y / 46;
    if (idx < 0 || idx >= aim_n) return;
    logic_ai_set_model(aim_ids[idx]);
    ui_toast("模型已保存");
    cfg_refresh();
    lv_scr_load_anim(scr_aicfg, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 220, 0, false);
}

static void models_rebuild(void)
{
    lv_obj_clean(aim_list);
    char buf[8192], cur[AI_MODEL_MAX];
    logic_ai_models(buf, sizeof buf);
    logic_ai_get_model(cur, sizeof cur);
    aim_n = 0;
    char *p = buf;
    while (p && *p && aim_n < AIM_MAX) {
        char *nl = strchr(p, '\n');
        if (nl) *nl = 0;
        if (*p) {
            snprintf(aim_ids[aim_n], AI_MODEL_MAX, "%s", p);
            int sel = (strcmp(p, cur) == 0);
            char label[AI_MODEL_MAX + 8];
            snprintf(label, sizeof label, "%s%s", sel ? "✓ " : "", p);
            lv_obj_t *r = mk_box(aim_list, 0, aim_n * 46, SCR_W - MARGIN * 2 - 20, 40,
                                 sel ? 0x1F1B15 : C_CARD, LV_OPA_COVER, 0);
            lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(r, model_pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)aim_n);
            lv_obj_t *l = lv_label_create(r);
            lv_label_set_text(l, label);
            lv_obj_set_style_text_font(l, ui_font(16), 0);
            lv_obj_set_style_text_color(l, lv_color_hex(sel ? C_ACCENT : C_TEXT), 0);
            lv_obj_align(l, LV_ALIGN_LEFT_MID, 12, 0);
            aim_n++;
        }
        if (!nl) break;
        p = nl + 1;
    }
    if (aim_n == 0) {
        lv_obj_t *l = lv_label_create(aim_list);
        lv_label_set_text(l, "（还没有模型列表，点右上「刷新」从接口获取）");
        lv_obj_set_style_text_font(l, ui_font(15), 0);
        lv_obj_set_style_text_color(l, lv_color_hex(C_DIM), 0);
    }
}

static void model_pick_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i >= 0 && i < aim_n) {
        logic_ai_set_model(aim_ids[i]);
        ui_toast("模型已保存");
    }
    cfg_refresh();
    lv_scr_load_anim(scr_aicfg, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 220, 0, false);
}

static void aim_tick(lv_timer_t *t)
{
    (void)t;
    char st[128];
    read_file(AI_STATUS, st, sizeof st);
    if (!aim_waiting) { lv_timer_pause(aim_timer); return; }
    if (!logic_ai_running() && strncmp(st, "running", 7) != 0) {
        aim_waiting = 0;
        models_rebuild();
        set_text(aim_status, aim_n ? "已获取模型列表" : (st[0] ? st : "获取失败"));
        lv_timer_pause(aim_timer);
    }
}

static void show_models(void)
{
    models_rebuild();
    char buf[64];
    if (logic_ai_models(buf, sizeof buf) == 0) {      /* nothing cached: fetch now */
        aim_waiting = 1;
        logic_ai_fetch_models();
        set_text(aim_status, "正在获取...");
        lv_timer_resume(aim_timer);
    }
    lv_scr_load_anim(scr_aimodels, LV_SCR_LOAD_ANIM_MOVE_LEFT, 220, 0, false);
}

static void models_back_cb(lv_event_t *e)
{
    (void)e;
    cfg_refresh();
    lv_scr_load_anim(scr_aicfg, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 220, 0, false);
}

static void models_refresh_cb(lv_event_t *e)
{
    (void)e;
    aim_waiting = 1;
    logic_ai_fetch_models();
    set_text(aim_status, "正在获取...");
    lv_timer_resume(aim_timer);
}

static void models_manual_cb(lv_event_t *e) { (void)e; show_aiin(F_MODEL); }
static void cfg_row_model_cb(lv_event_t *e) { (void)e; show_models(); }

/* ============================== AI chat ============================== */

static void ai_compose(int on);
static void ai_tick(lv_timer_t *t);
static void ai_scroll_bottom(void);
static void ai_set_send_label(void);

static void ai_send_cb(lv_event_t *e)
{
    (void)e;
    if (ai_waiting) {                    /* acts as 停止 while a request runs */
        logic_ai_stop();
        snprintf(conv + strlen(conv), CONV_MAX - strlen(conv), "\n\n[已停止]");
        ai_waiting = 0;
        ai_set_send_label();
        set_text(ai_log, conv);
        ai_scroll_bottom();
        return;
    }
    const char *p = lv_textarea_get_text(ai_input);
    if (!p || !p[0]) { ui_toast("请输入内容"); return; }
    if (!logic_ai_configured()) {
        ui_toast("请先配置 API");
        cfg_refresh();
        lv_scr_load_anim(scr_aicfg, LV_SCR_LOAD_ANIM_MOVE_LEFT, 220, 0, false);
        return;
    }
    /* copy it out first: the pointer returned by lv_textarea_get_text() points
     * into the widget's own buffer, which clearing the field would wipe */
    char prompt[640];
    snprintf(prompt, sizeof prompt, "%s", p);

    /* fold the question into the conversation, then start the backend */
    snprintf(conv + strlen(conv), CONV_MAX - strlen(conv), "%s你: %s",
             conv[0] ? "\n\n" : "", prompt);
    lv_textarea_set_text(ai_input, "");
    ai_compose(0);
    ai_waiting = 1;
    ai_set_send_label();
    set_text(ai_status, "请求中...");
    if (!logic_ai_ask(prompt)) {
        ai_waiting = 0;
        ai_set_send_label();
        snprintf(conv + strlen(conv), CONV_MAX - strlen(conv), "\n\n[无法启动后端]");
        set_text(ai_log, conv);
        return;
    }
    set_text(ai_log, conv);
    ai_scroll_bottom();
    lv_timer_resume(ai_timer);
}

static void ai_clear_cb(lv_event_t *e)
{
    (void)e;
    conv[0] = 0;
    set_text(ai_log, "（还没有对话）");
    set_text(ai_status, "就绪");
}

static void ai_input_cb(lv_event_t *e) { (void)e; ai_compose(1); }

static void ai_kb_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_READY)       ai_send_cb(NULL);
    else if (c == LV_EVENT_CANCEL) ai_compose(0);
}

static void ai_scroll_bottom(void)
{
    lv_obj_update_layout(ai_log_box);
    lv_obj_scroll_to_y(ai_log_box, LV_COORD_MAX, LV_ANIM_OFF);
}

static void ai_set_send_label(void)
{
    lv_obj_t *l = lv_obj_get_child(ai_send, 0);
    if (l) lv_label_set_text(l, ai_waiting ? "停止" : "发送");
}

/* typing mode keeps only the input above the keyboard, so nothing is covered */
static void ai_compose(int on)
{
    if (on) {
        lv_obj_add_flag(ai_log_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(ai_kb, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(ai_input, MARGIN, 96);
        lv_keyboard_set_textarea(ai_kb, ai_input);
        lv_obj_add_state(ai_input, LV_STATE_FOCUSED);
    } else {
        lv_obj_clear_flag(ai_log_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(ai_kb, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(ai_input, MARGIN, 322);
        lv_obj_clear_state(ai_input, LV_STATE_FOCUSED);
        lv_obj_invalidate(lv_scr_act());
    }
}

static void ai_tick(lv_timer_t *t)
{
    (void)t;
    char ans[CONV_MAX], st[128];
    read_file(AI_OUT, ans, sizeof ans);
    read_file(AI_STATUS, st, sizeof st);

    if (ai_waiting) {
        char full[CONV_MAX * 2];
        snprintf(full, sizeof full, "%s\n\nAI: %s", conv, ans);
        set_text(ai_log, full);
        ai_scroll_bottom();
        char line[160];
        snprintf(line, sizeof line, "请求中... %.0f 字", (double)strlen(ans));
        set_text(ai_status, line);
    }

    int run = logic_ai_running();
    if (ai_waiting && !run && strncmp(st, "running", 7) != 0) {
        /* finished: keep the answer in the transcript */
        if (ans[0] && strncmp(st, "error", 5) != 0)
            snprintf(conv + strlen(conv), CONV_MAX - strlen(conv), "\n\nAI: %s", ans);
        else if (strncmp(st, "error", 5) == 0)
            snprintf(conv + strlen(conv), CONV_MAX - strlen(conv), "\n\n[错误] %s", st + 6);
        if (strlen(conv) > CONV_MAX - 1200)
            memmove(conv, conv + strlen(conv) - (CONV_MAX - 1200), 1201);
        ai_waiting = 0;
        ai_set_send_label();
        set_text(ai_log, conv);
        set_text(ai_status, strncmp(st, "error", 5) == 0 ? "出错" : "就绪");
        ai_scroll_bottom();
        lv_timer_pause(ai_timer);
    }
}

/* ============================== build ============================== */
void ui_more_init(void)
{
    /* 更多 */
    scr_more = mk_screen("更多", more_back_cb);
    more_net_val = mk_label(scr_more, "", 14, 0x6B655C, MARGIN, 224);

    /* AI chat */
    scr_ai = mk_screen("智能对话", ai_back_cb);
    mk_pill(scr_ai, SCR_W - MARGIN - 94, 12, 94, "设置", ai_open_cfg_cb);
    mk_pill(scr_ai, SCR_W - MARGIN - 94 - 100, 12, 92, "复制", ai_copy_cb);

    ai_log_box = lv_obj_create(scr_ai);
    /* follow the gallery's mk_list: override styles instead of
     * lv_obj_remove_style_all(), which breaks a scrollable container's
     * clipping so the box and its label never get drawn */
    lv_obj_set_pos(ai_log_box, MARGIN, TOP_H + 4);
    lv_obj_set_size(ai_log_box, SCR_W - MARGIN * 2, 236);
    lv_obj_set_style_bg_color(ai_log_box, lv_color_hex(C_CARD), 0);
    lv_obj_set_style_bg_opa(ai_log_box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(ai_log_box, 0, 0);
    lv_obj_set_style_radius(ai_log_box, 0, 0);
    lv_obj_set_style_pad_all(ai_log_box, 10, 0);
    lv_obj_set_scroll_dir(ai_log_box, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(ai_log_box, LV_SCROLLBAR_MODE_AUTO);

    ai_log = lv_label_create(ai_log_box);
    lv_obj_set_width(ai_log, SCR_W - MARGIN * 2 - 24);
    lv_label_set_long_mode(ai_log, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(ai_log, ui_font(17), 0);
    lv_obj_set_style_text_color(ai_log, lv_color_hex(C_TEXT), 0);
    lv_label_set_text(ai_log, "（还没有对话）");

    ai_status = mk_label(scr_ai, "就绪", 15, C_DIM, MARGIN, 300);

    ai_input = lv_textarea_create(scr_ai);
    lv_obj_set_pos(ai_input, MARGIN, 322);
    lv_obj_set_size(ai_input, 470, 46);
    lv_textarea_set_one_line(ai_input, true);
    lv_textarea_set_max_length(ai_input, 600);
    lv_textarea_set_placeholder_text(ai_input, "输入问题...");
    lv_obj_set_style_bg_color(ai_input, lv_color_hex(C_CARD), 0);
    lv_obj_set_style_bg_opa(ai_input, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(ai_input, 1, 0);
    lv_obj_set_style_border_color(ai_input, lv_color_hex(0xF2F0EC), 0);
    lv_obj_set_style_border_opa(ai_input, LV_OPA_20, 0);
    lv_obj_set_style_radius(ai_input, 0, 0);
    lv_obj_set_style_text_color(ai_input, lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_text_font(ai_input, ui_font(18), 0);
    lv_obj_set_style_pad_left(ai_input, 12, 0);
    lv_obj_set_style_pad_ver(ai_input, 6, 0);
    lv_obj_add_event_cb(ai_input, ai_input_cb, LV_EVENT_CLICKED, NULL);

    ai_send = mk_pill(scr_ai, 500, 328, 92, "发送", ai_send_cb);
    mk_pill(scr_ai, 604, 328, 90, "清空", ai_clear_cb);

    ai_kb = lv_keyboard_create(scr_ai);
    lv_obj_set_size(ai_kb, SCR_W, 236);
    lv_obj_align(ai_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_add_event_cb(ai_kb, ai_kb_cb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(ai_kb, ai_kb_cb, LV_EVENT_CANCEL, NULL);
    lv_obj_set_style_bg_color(ai_kb, lv_color_hex(0x14120F), 0);
    lv_obj_set_style_bg_opa(ai_kb, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(ai_kb, 0, 0);
    lv_obj_set_style_pad_all(ai_kb, 5, 0);
    lv_obj_set_style_text_font(ai_kb, ui_font(20), 0);
    lv_obj_set_style_bg_color(ai_kb, lv_color_hex(0x232019), LV_PART_ITEMS);
    lv_obj_set_style_bg_opa(ai_kb, LV_OPA_COVER, LV_PART_ITEMS);
    lv_obj_set_style_text_color(ai_kb, lv_color_hex(0xF2F0EC), LV_PART_ITEMS);
    lv_obj_set_style_radius(ai_kb, 0, LV_PART_ITEMS);
    lv_obj_set_style_border_width(ai_kb, 0, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(ai_kb, lv_color_hex(C_ACCENT), LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_add_flag(ai_kb, LV_OBJ_FLAG_HIDDEN);

    ai_timer = lv_timer_create(ai_tick, 150, NULL);
    lv_timer_pause(ai_timer);

    /* AI settings */
    scr_aicfg = mk_screen("智能对话设置", aicfg_back_cb);
    cfg_val[0] = mk_cfg_row(scr_aicfg, 62,  "接口地址",  cfg_row_base_cb);
    cfg_val[1] = mk_cfg_row(scr_aicfg, 112, "接口密钥",  cfg_row_key_cb);
    cfg_val[2] = mk_cfg_row(scr_aicfg, 162, "模型",      cfg_row_model_cb);
    cfg_val[3] = mk_cfg_row(scr_aicfg, 212, "思考强度",  cfg_row_effort_cb);
    cfg_val[4] = mk_cfg_row(scr_aicfg, 262, "流式输出",  cfg_row_stream_cb);
    mk_cfg_row(scr_aicfg, 312, "从 api.json 导入", cfg_row_import_cb);
    mk_label(scr_aicfg, "点「模型」可从接口一键获取列表；api.json 放在 DCIM 目录即可覆盖这里的设置。",
             13, 0x6B655C, MARGIN, 362);

    /* model picker */
    scr_aimodels = mk_screen("选择模型", models_back_cb);
    mk_pill(scr_aimodels, SCR_W - MARGIN - 94, 12, 94, "刷新", models_refresh_cb);
    mk_pill(scr_aimodels, SCR_W - MARGIN - 94 - 106, 12, 98, "手动输入", models_manual_cb);
    aim_status = mk_label(scr_aimodels, "就绪", 14, C_DIM, MARGIN, TOP_H + 2);
    aim_list = lv_obj_create(scr_aimodels);
    lv_obj_set_pos(aim_list, MARGIN, TOP_H + 24);
    lv_obj_set_size(aim_list, SCR_W - MARGIN * 2, SCR_H - TOP_H - 32);
    lv_obj_set_style_bg_opa(aim_list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(aim_list, 0, 0);
    lv_obj_set_style_radius(aim_list, 0, 0);
    lv_obj_set_style_pad_all(aim_list, 0, 0);
    lv_obj_set_scroll_dir(aim_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(aim_list, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_add_flag(aim_list, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(aim_list, aim_list_cb, LV_EVENT_CLICKED, NULL);
    aim_timer = lv_timer_create(aim_tick, 250, NULL);
    lv_timer_pause(aim_timer);

    /* text entry */
    scr_aiin = mk_screen("接口地址", aiin_back_cb);
    in_title = mk_label(scr_aiin, "", 22, C_TEXT, MARGIN + 106, 18);
    mk_pill(scr_aiin, SCR_W - MARGIN - 94, 12, 94, "确定", aiin_ok_cb);

    in_ta = lv_textarea_create(scr_aiin);
    lv_obj_set_pos(in_ta, MARGIN, 62);
    lv_obj_set_size(in_ta, SCR_W - MARGIN * 2, 50);
    lv_textarea_set_one_line(in_ta, true);
    lv_textarea_set_max_length(in_ta, AI_BASE_MAX - 1);
    lv_textarea_set_placeholder_text(in_ta, "输入...");
    lv_obj_set_style_bg_color(in_ta, lv_color_hex(C_CARD), 0);
    lv_obj_set_style_bg_opa(in_ta, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(in_ta, 1, 0);
    lv_obj_set_style_border_color(in_ta, lv_color_hex(0xF2F0EC), 0);
    lv_obj_set_style_border_opa(in_ta, LV_OPA_20, 0);
    lv_obj_set_style_radius(in_ta, 0, 0);
    lv_obj_set_style_text_color(in_ta, lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_text_font(in_ta, ui_font(20), 0);
    lv_obj_set_style_pad_left(in_ta, 14, 0);
    lv_obj_set_style_pad_ver(in_ta, 8, 0);

    kb_in = lv_keyboard_create(scr_aiin);
    lv_obj_set_size(kb_in, SCR_W, 236);
    lv_obj_align(kb_in, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_textarea(kb_in, in_ta);
    lv_obj_add_event_cb(kb_in, aiin_kb_cb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(kb_in, aiin_kb_cb, LV_EVENT_CANCEL, NULL);
    lv_obj_set_style_bg_color(kb_in, lv_color_hex(0x14120F), 0);
    lv_obj_set_style_bg_opa(kb_in, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(kb_in, 0, 0);
    lv_obj_set_style_pad_all(kb_in, 5, 0);
    lv_obj_set_style_text_font(kb_in, ui_font(20), 0);
    lv_obj_set_style_bg_color(kb_in, lv_color_hex(0x232019), LV_PART_ITEMS);
    lv_obj_set_style_bg_opa(kb_in, LV_OPA_COVER, LV_PART_ITEMS);
    lv_obj_set_style_text_color(kb_in, lv_color_hex(0xF2F0EC), LV_PART_ITEMS);
    lv_obj_set_style_radius(kb_in, 0, LV_PART_ITEMS);
    lv_obj_set_style_border_width(kb_in, 0, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(kb_in, lv_color_hex(C_ACCENT), LV_PART_ITEMS | LV_STATE_PRESSED);
}

void ui_show_more(void)
{
    char b[AI_BASE_MAX], m[AI_MODEL_MAX];
    logic_ai_get_base(b, sizeof b);
    logic_ai_get_model(m, sizeof m);
    char t[256];
    snprintf(t, sizeof t, "答：%s / %s", b[0] ? b : "未配置", m[0] ? m : "-");
    set_text(more_net_val, t);
    lv_scr_load_anim(scr_more, LV_SCR_LOAD_ANIM_MOVE_LEFT, 220, 0, false);
}

void ui_show_ai(void)
{
    ai_compose(0);
    set_text(ai_log, conv[0] ? conv : "（还没有对话）");
    set_text(ai_status, "就绪");
    ai_set_send_label();
    lv_scr_load_anim(scr_ai, LV_SCR_LOAD_ANIM_MOVE_LEFT, 220, 0, false);
}

void ui_show_rid(void) { logic_rid_open(); }
