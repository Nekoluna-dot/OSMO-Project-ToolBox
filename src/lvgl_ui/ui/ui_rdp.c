/* 远程桌面 (RDP) front end.
 *
 * The heavy lifting is done by the long-running helper `rdp-client`, which owns
 * the FreeRDP connection and publishes the screen through a shared file.  This
 * file is therefore only:
 *
 *   - a settings screen (host / user / password / resolution, saved to
 *     $SC/rdp.cfg - the exact file the helper reads)
 *   - a session screen that blits /tmp/rdp-frame.bin and feeds touch + keyboard
 *     back through /tmp/rdp-input
 *
 * Frame format (see rdp-client.c): a 64-byte header, then w*h BGRA pixels of
 * the *already fitted* image, so this side does a plain 1:1 copy.
 */
#include "lvgl.h"
#include "ui.h"
#include "logic.h"
#include "ui_font.h"
#include "kit/kit.h"
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SCR_W    712
#define SCR_H    400
#define MARGIN   18

#define C_BG     0x000000
#define C_TEXT   0xF2F0EC
#define C_DIM    0x8C8880
#define C_ACCENT K_ACCENT
#define C_CARD   0x14120F
#define C_LINE   0x232019

#define SC          "/mnt/media_rw/emulated/StoryCam"
#define RDP_CFG     SC "/rdp.cfg"
#define RDP_FRAME   "/tmp/rdp-frame.bin"
#define RDP_INPUT   "/tmp/rdp-input"
#define RDP_STATUS  "/tmp/rdp.status"
#define RDP_PID     "/tmp/rdp.pid"

struct frame_hdr {
    unsigned magic;
    int w, h, stride;
    unsigned seq;
    int src_w, src_h;
    int off_x, off_y;
    int num, den;
    int pad[3];
};

#define NRES 4
static const int RES_W[NRES] = { 1280, 1920, 1024, 800 };
static const int RES_H[NRES] = { 720, 1080, 768, 600 };

static lv_obj_t *scr_rdpcfg, *scr_rdp, *scr_rdpin;
static lv_obj_t *cfg_val[4];
static lv_obj_t *ses_status, *rdp_img, *rdp_kb, *ses_bar, *ses_msg;
static lv_obj_t *in_title, *in_ta, *kb_in, *kb_ta;
static lv_timer_t *rdp_timer;

static char  r_host[128] = "192.168.1.76", r_user[64] = "Administrator", r_pass[64];
static int   r_res = 0;
static int   in_field;
enum { F_HOST, F_USER, F_PASS };

static uint8_t *fb[2];
static lv_img_dsc_t dsc[2];
static int  fb_cur;
static unsigned last_seq;
static int  pumping;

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

static void run_sh(const char *fmt, ...)
{
    char cmd[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(cmd, sizeof cmd, fmt, ap);
    va_end(ap);
    if (system(cmd) < 0) { /* best effort */ }
}

/* ------------------------------ settings ------------------------------ */
static void cfg_save(void)
{
    FILE *f = fopen(RDP_CFG ".tmp", "w");
    if (!f) return;
    fprintf(f, "host=%s\nuser=%s\npass=%s\nport=3389\nwidth=%d\nheight=%d\n",
            r_host, r_user, r_pass, RES_W[r_res], RES_H[r_res]);
    fclose(f);
    rename(RDP_CFG ".tmp", RDP_CFG);
}

static void cfg_load(void)
{
    FILE *f = fopen(RDP_CFG, "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char k[64], v[256];
        if (sscanf(line, "%63[^=]=%255[^\n]", k, v) != 2) continue;
        if (!strcmp(k, "host")) snprintf(r_host, sizeof r_host, "%s", v);
        else if (!strcmp(k, "user")) snprintf(r_user, sizeof r_user, "%s", v);
        else if (!strcmp(k, "pass")) snprintf(r_pass, sizeof r_pass, "%s", v);
        else if (!strcmp(k, "width")) {
            int w = atoi(v);
            for (int i = 0; i < NRES; i++) if (RES_W[i] == w) r_res = i;
        }
    }
    fclose(f);
}

static void cfg_refresh(void)
{
    char b[160];
    set_text(cfg_val[0], r_host);
    set_text(cfg_val[1], r_user);
    if (r_pass[0]) {
        size_t n = strlen(r_pass);
        snprintf(b, sizeof b, "已设置 (%.*s...)", n > 3 ? 3 : 0, r_pass);
        set_text(cfg_val[2], b);
    } else {
        set_text(cfg_val[2], "未设置");
    }
    snprintf(b, sizeof b, "%d x %d", RES_W[r_res], RES_H[r_res]);
    set_text(cfg_val[3], b);
}

static void rdp_back_cb(lv_event_t *e) { (void)e; ui_show_tools(); }

/* ------------------------------ text input ------------------------------ */
static void aiin_back(void);

static void in_ok(void)
{
    const char *v = lv_textarea_get_text(in_ta);
    if (in_field == F_HOST) snprintf(r_host, sizeof r_host, "%s", v);
    else if (in_field == F_USER) snprintf(r_user, sizeof r_user, "%s", v);
    else snprintf(r_pass, sizeof r_pass, "%s", v);
    cfg_save();
    cfg_refresh();
    lv_scr_load_anim(scr_rdpcfg, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 220, 0, false);
}

static void in_back_cb(lv_event_t *e) { (void)e; in_ok(); }
static void in_kb_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_READY) in_ok();
    else if (c == LV_EVENT_CANCEL) lv_scr_load_anim(scr_rdpcfg, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 220, 0, false);
}

static void show_input(int field)
{
    in_field = field;
    lv_label_set_text(in_title, field == F_HOST ? "主机" : field == F_USER ? "用户名" : "密码");
    lv_textarea_set_text(in_ta, field == F_HOST ? r_host : field == F_USER ? r_user : r_pass);
    lv_keyboard_set_textarea(kb_in, in_ta);
    lv_scr_load_anim(scr_rdpin, LV_SCR_LOAD_ANIM_MOVE_LEFT, 220, 0, false);
}

static void cfg_host_cb(lv_event_t *e) { (void)e; show_input(F_HOST); }
static void cfg_user_cb(lv_event_t *e) { (void)e; show_input(F_USER); }
static void cfg_pass_cb(lv_event_t *e) { (void)e; show_input(F_PASS); }
static void cfg_res_cb(lv_event_t *e)
{
    (void)e;
    r_res = (r_res + 1) % NRES;
    cfg_save();
    cfg_refresh();
}

/* ------------------------------ session ------------------------------ */
static void input_line(const char *fmt, ...)
{
    char b[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    FILE *f = fopen(RDP_INPUT, "a");
    if (!f) return;
    fputs(b, f);
    fputc('\n', f);
    fclose(f);
}

static void ses_touch_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_get_act();
    if (!indev) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    static lv_point_t last;
    if (c == LV_EVENT_PRESSED) {
        input_line("m %d %d 1", p.x, p.y);
        last = p;
    } else if (c == LV_EVENT_PRESSING) {
        /* LVGL fires this on every input read; only forward real movement */
        if (p.x != last.x || p.y != last.y) {
            input_line("m %d %d 0", p.x, p.y);
            last = p;
        }
    } else if (c == LV_EVENT_RELEASED) {
        input_line("m %d %d 2", p.x, p.y);
        last = p;
    }
}

static void kb_send_cb(lv_event_t *e)
{
    /* the keyboard is bound to a hidden textarea: diff it to know what to send */
    (void)e;
    static char prev[256];
    const char *cur = lv_textarea_get_text(kb_ta);
    size_t n = strlen(cur), pn = strlen(prev);
    if (n > pn) {
        for (size_t i = pn; i < n; i++) input_line("t %c", cur[i]);
    } else if (n < pn) {
        for (size_t i = n; i < pn; i++) input_line("k backspace 1");
    }
    snprintf(prev, sizeof prev, "%s", cur);
}

static void rdp_kb_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_READY) {
        input_line("k enter 1");
        input_line("k enter 0");
    } else if (c == LV_EVENT_CANCEL) {
        lv_obj_add_flag(rdp_kb, LV_OBJ_FLAG_HIDDEN);
    }
}

static void ses_kb_cb(lv_event_t *e)
{
    (void)e;
    lv_obj_clear_flag(rdp_kb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(rdp_kb);
}

static void ses_leave(void)
{
    FILE *f = fopen(RDP_PID, "r");
    if (f) {
        int pid = 0;
        if (fscanf(f, "%d", &pid) == 1 && pid > 0) kill(pid, SIGTERM);
        fclose(f);
        unlink(RDP_PID);
    }
    run_sh("pkill -f '[r]dp-client --config' >/dev/null 2>&1");
    lv_timer_pause(rdp_timer);
    pumping = 0;
    last_seq = 0;
}

static void ses_quit_cb(lv_event_t *e)
{
    (void)e;
    ses_leave();
    lv_scr_load_anim(scr_rdpcfg, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 220, 0, false);
}

static void ses_back_cb(lv_event_t *e)
{
    (void)e;                       /* keep the session, just hide the screen */
    lv_timer_pause(rdp_timer);
    pumping = 0;
    ui_show_tools();
}

/* one pump: header first, then the pixels only when the sequence moved */
static void rdp_pump(lv_timer_t *t)
{
    (void)t;
    FILE *f = fopen(RDP_FRAME, "rb");
    if (!f) return;
    struct frame_hdr h;
    if (fread(&h, 1, sizeof h, f) != sizeof h) { fclose(f); return; }
    {
        static int dbg;
        if (++dbg % 20 == 1) {
            FILE *lg = fopen("/tmp/rdp-pump.log", "a");
            if (lg) {
                fprintf(lg, "pump: magic=%08x %dx%d stride=%d seq=%u last=%u ok=%d\n",
                        h.magic, h.w, h.h, h.stride, h.seq, last_seq,
                        (h.magic == 0x6B655C46 && h.w > 0 && h.h > 0 && h.w <= SCR_W && h.h <= SCR_H));
                fclose(lg);
            }
        }
    }
    if (h.magic != 0x6B655C46 || h.w <= 0 || h.h <= 0 || h.w > SCR_W || h.h > SCR_H) {
        fclose(f);
        return;
    }
    if (h.seq == last_seq) { fclose(f); return; }
    size_t need = (size_t)h.stride * h.h;
    if (!fb[0]) {
        fb[0] = malloc((size_t)SCR_W * SCR_H * 4);
        fb[1] = malloc((size_t)SCR_W * SCR_H * 4);
        if (!fb[0] || !fb[1]) { fclose(f); return; }
        memset(fb[0], 0, (size_t)SCR_W * SCR_H * 4);
        memset(fb[1], 0, (size_t)SCR_W * SCR_H * 4);
        dsc[0].data = fb[0];        /* the descriptors must point at the buffers */
        dsc[1].data = fb[1];
    }
    int nxt = fb_cur ^ 1;
    memset(fb[nxt], 0, (size_t)SCR_W * SCR_H * 4);
    /* rows go into the buffer with the screen stride */
    for (int y = 0; y < h.h; y++) {
        if (fread(fb[nxt] + (size_t)y * SCR_W * 4, 1, (size_t)h.w * 4, f) != (size_t)h.w * 4)
            break;
        fseek(f, h.stride - h.w * 4, SEEK_CUR);
    }
    fclose(f);
    fb_cur = nxt;
    last_seq = h.seq;
    lv_img_set_src(rdp_img, &dsc[fb_cur]);      /* alternate: forces a redraw */
}

static void rdp_status_tick(lv_timer_t *t)
{
    (void)t;
    char b[256];
    FILE *f = fopen(RDP_STATUS, "r");
    if (f) {
        size_t n = fread(b, 1, sizeof b - 1, f);
        b[n] = 0;
        fclose(f);
    } else {
        snprintf(b, sizeof b, "未运行");
    }
    char *nl = strchr(b, '\n');
    if (nl) *nl = 0;
    set_text(ses_status, b);
    if (!ses_msg) return;
    if (strncmp(b, "error", 5) == 0) {
        char m[400];
        snprintf(m, sizeof m, "%s\n\n点「断开」返回设置，检查主机 / 用户名 / 密码", b);
        set_text(ses_msg, m);
        lv_obj_clear_flag(ses_msg, LV_OBJ_FLAG_HIDDEN);
    } else if (strncmp(b, "connecting", 10) == 0) {
        set_text(ses_msg, "正在连接…");
        lv_obj_clear_flag(ses_msg, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(ses_msg, LV_OBJ_FLAG_HIDDEN);
    }
}

static void rdp_connect_cb(lv_event_t *e)
{
    (void)e;
    if (!r_host[0]) { ui_toast("请先填主机"); return; }
    cfg_save();
    run_sh("sh " SC "/rdp-start.sh %d %d >/dev/null 2>&1 &", RES_W[r_res], RES_H[r_res]);
    last_seq = 0;
    lv_scr_load_anim(scr_rdp, LV_SCR_LOAD_ANIM_MOVE_LEFT, 220, 0, false);
    lv_timer_resume(rdp_timer);
    pumping = 1;
}

/* ------------------------------ build ------------------------------ */
void ui_rdp_init(void)
{
    cfg_load();

    /* settings */
    scr_rdpcfg = mk_screen("远程桌面", rdp_back_cb);
    const char *names[4] = { "主机", "用户名", "密码", "分辨率" };
    lv_event_cb_t cbs[4] = { cfg_host_cb, cfg_user_cb, cfg_pass_cb, cfg_res_cb };
    for (int i = 0; i < 4; i++) {
        int y = 70 + i * 54;
        lv_obj_t *r = mk_box(scr_rdpcfg, MARGIN, y, SCR_W - MARGIN * 2, 46, C_CARD, LV_OPA_COVER, 0);
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(r, lv_color_hex(0xF2F0EC), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(r, (lv_opa_t)14, LV_STATE_PRESSED);
        lv_obj_add_event_cb(r, cbs[i], LV_EVENT_CLICKED, NULL);
        lv_obj_t *l = lv_label_create(r);
        lv_label_set_text(l, names[i]);
        lv_obj_set_style_text_font(l, ui_font(19), 0);
        lv_obj_set_style_text_color(l, lv_color_hex(C_TEXT), 0);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 16, 0);
        cfg_val[i] = lv_label_create(r);
        lv_obj_set_style_text_font(cfg_val[i], ui_font(16), 0);
        lv_obj_set_style_text_color(cfg_val[i], lv_color_hex(C_ACCENT), 0);
        lv_obj_align(cfg_val[i], LV_ALIGN_RIGHT_MID, -16, 0);
        lv_obj_set_width(cfg_val[i], 380);
        lv_label_set_long_mode(cfg_val[i], LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(cfg_val[i], LV_TEXT_ALIGN_RIGHT, 0);
    }
    mk_pill(scr_rdpcfg, MARGIN, 300, 150, "连接", rdp_connect_cb);
    mk_label(scr_rdpcfg, "画面按屏幕尺寸自适应；点分辨率可切换目标，支持多套配置。",
             13, 0x6B655C, MARGIN + 166, 312);

    /* session */
    scr_rdp = lv_obj_create(NULL);
    lv_obj_remove_style_all(scr_rdp);
    lv_obj_set_style_bg_color(scr_rdp, lv_color_hex(C_BG), 0);
    lv_obj_set_style_bg_opa(scr_rdp, LV_OPA_COVER, 0);

    lv_obj_t *touch = mk_box(scr_rdp, 0, 0, SCR_W, SCR_H, C_BG, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(touch, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(touch, ses_touch_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(touch, ses_touch_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(touch, ses_touch_cb, LV_EVENT_RELEASED, NULL);

    rdp_img = lv_img_create(scr_rdp);
    lv_obj_set_pos(rdp_img, 0, 0);
    lv_obj_add_flag(rdp_img, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(rdp_img, ses_touch_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(rdp_img, ses_touch_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(rdp_img, ses_touch_cb, LV_EVENT_RELEASED, NULL);

    ses_bar = lv_obj_create(scr_rdp);
    lv_obj_remove_style_all(ses_bar);
    lv_obj_set_pos(ses_bar, 0, 0);
    lv_obj_set_size(ses_bar, SCR_W, 46);
    lv_obj_set_style_bg_color(ses_bar, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(ses_bar, (lv_opa_t)150, 0);
    lv_obj_clear_flag(ses_bar, LV_OBJ_FLAG_SCROLLABLE);
    mk_pill(ses_bar, 12, 6, 74, "返回", ses_back_cb);
    mk_pill(ses_bar, 94, 6, 74, "键盘", ses_kb_cb);
    mk_pill(ses_bar, 176, 6, 74, "断开", ses_quit_cb);
    ses_status = mk_label(ses_bar, "连接中...", 14, C_DIM, 268, 15);

    /* centred notice: shown while connecting and when the helper reports a
     * failure, so the screen is never just black with no explanation */
    ses_msg = lv_label_create(scr_rdp);
    lv_obj_set_width(ses_msg, 600);
    lv_label_set_long_mode(ses_msg, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(ses_msg, ui_font(19), 0);
    lv_obj_set_style_text_color(ses_msg, lv_color_hex(0xF2F0EC), 0);
    lv_obj_set_style_text_align(ses_msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(ses_msg, LV_ALIGN_CENTER, 0, 12);
    lv_label_set_text(ses_msg, "");
    lv_obj_add_flag(ses_msg, LV_OBJ_FLAG_HIDDEN);

    rdp_kb = lv_keyboard_create(scr_rdp);
    lv_obj_set_size(rdp_kb, SCR_W, 236);
    lv_obj_align(rdp_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_add_event_cb(rdp_kb, rdp_kb_cb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(rdp_kb, rdp_kb_cb, LV_EVENT_CANCEL, NULL);
    lv_obj_set_style_bg_color(rdp_kb, lv_color_hex(0x14120F), 0);
    lv_obj_set_style_bg_opa(rdp_kb, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(rdp_kb, 0, 0);
    lv_obj_set_style_pad_all(rdp_kb, 5, 0);
    lv_obj_set_style_text_font(rdp_kb, ui_font(20), 0);
    lv_obj_set_style_bg_color(rdp_kb, lv_color_hex(0x232019), LV_PART_ITEMS);
    lv_obj_set_style_bg_opa(rdp_kb, LV_OPA_COVER, LV_PART_ITEMS);
    lv_obj_set_style_text_color(rdp_kb, lv_color_hex(0xF2F0EC), LV_PART_ITEMS);
    lv_obj_set_style_radius(rdp_kb, 0, LV_PART_ITEMS);
    lv_obj_set_style_border_width(rdp_kb, 0, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(rdp_kb, lv_color_hex(C_ACCENT), LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_add_flag(rdp_kb, LV_OBJ_FLAG_HIDDEN);

    /* the keyboard types into a hidden textarea; its diff is what we send */
    /* parked outside the screen but still visible: LVGL does not keep hidden
     * textareas updated, so a HIDDEN one never fires VALUE_CHANGED */
    kb_ta = lv_textarea_create(scr_rdp);
    lv_obj_set_pos(kb_ta, -1200, -1200);
    lv_obj_set_size(kb_ta, 200, 40);
    lv_keyboard_set_textarea(rdp_kb, kb_ta);
    lv_obj_add_event_cb(kb_ta, kb_send_cb, LV_EVENT_VALUE_CHANGED, NULL);

    /* text entry screen */
    scr_rdpin = mk_screen("主机", in_back_cb);
    in_title = mk_label(scr_rdpin, "", 22, C_TEXT, MARGIN + 106, 18);
    mk_pill(scr_rdpin, SCR_W - MARGIN - 84, 12, 84, "确定", in_back_cb);
    lv_obj_t *ta = lv_textarea_create(scr_rdpin);
    lv_obj_set_pos(ta, MARGIN, 62);
    lv_obj_set_size(ta, SCR_W - MARGIN * 2, 50);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_max_length(ta, 120);
    lv_obj_set_style_bg_color(ta, lv_color_hex(C_CARD), 0);
    lv_obj_set_style_bg_opa(ta, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(ta, 1, 0);
    lv_obj_set_style_border_color(ta, lv_color_hex(0xF2F0EC), 0);
    lv_obj_set_style_border_opa(ta, LV_OPA_20, 0);
    lv_obj_set_style_radius(ta, 0, 0);
    lv_obj_set_style_text_color(ta, lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_text_font(ta, ui_font(20), 0);
    lv_obj_set_style_pad_left(ta, 14, 0);
    in_ta = ta;                      /* the entry screen owns in_ta from here */
    kb_in = lv_keyboard_create(scr_rdpin);
    lv_obj_set_size(kb_in, SCR_W, 236);
    lv_obj_align(kb_in, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_textarea(kb_in, ta);
    lv_obj_add_event_cb(kb_in, in_kb_cb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(kb_in, in_kb_cb, LV_EVENT_CANCEL, NULL);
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

    /* image descriptors over the two frame buffers */
    for (int i = 0; i < 2; i++) {
        dsc[i].header.always_zero = 0;
        dsc[i].header.cf = LV_IMG_CF_TRUE_COLOR;
        dsc[i].header.w = SCR_W;
        dsc[i].header.h = SCR_H;
        dsc[i].data_size = (uint32_t)SCR_W * SCR_H * 4;
        dsc[i].data = NULL;
    }

    rdp_timer = lv_timer_create(rdp_pump, 60, NULL);
    lv_timer_pause(rdp_timer);
    lv_timer_create(rdp_status_tick, 500, NULL);

    cfg_refresh();
}

void ui_show_rdp(void)
{
    cfg_refresh();
    lv_scr_load_anim(scr_rdpcfg, LV_SCR_LOAD_ANIM_MOVE_LEFT, 220, 0, false);
}
