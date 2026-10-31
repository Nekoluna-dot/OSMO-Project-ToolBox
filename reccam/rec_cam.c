/* rec-cam — 独立的高级自定义录像 UI（不集成在桌面里）
 *
 * 全屏取景器 + 专业控制：曝光模式/时间、ISO、白平衡、分辨率、帧率、画质(QP)、
 * 防抖状态、录制时长、剩余空间。相机操作全部走 shell（qtiqmmfsrc / djiqmmfsrc），
 * UI 只负责呈现与下命令，状态通过 /tmp/reccam.status 回读。
 *
 * 平台层复用 lvgl_port.c（Wayland wl_shm + evdev 触摸），不做任何相机假设。 */
#include "lvgl.h"
#include "lvgl_port.h"
#include "ui_font.h"

#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---------------------------------------------------------------- layout */
#define SCR_W      712
#define SCR_H      400
#define MARGIN     10
#define C_BG       0x000000
#define C_TEXT     0xeceef2
#define C_DIM      0x8a8f99
#define C_ACCENT   0xda3633        /* 录制红（仅录制态使用） */
#define C_GREEN    0x3fb950
#define C_CARD     0x0b0c0e
#define C_LINE     0x24262a
#define C_AMBER    0xd6a032

#define SC_DIR     "/mnt/media_rw/emulated/StoryCam"
#define ST_FILE    "/tmp/reccam.status"
#define PREVIEW    "/tmp/reccam-preview.bin"
#define REC_DIR    "/mnt/media_rw/emulated/DCIM"

static volatile sig_atomic_t g_run = 1;
static volatile sig_atomic_t g_snap = 0;

static void on_term(int s) { (void)s; g_run = 0; }
static void on_usr1(int s) { (void)s; g_snap = 1; }

/* ---------------------------------------------------------------- preview */
#define PV_W 470
#define PV_H 264
#define PV_RAW   "/tmp/reccam-preview.raw"
#define PV_STAMP "/tmp/reccam-preview.stamp"
#define PAUSE_FILE "/tmp/reccam.pause"

static lv_obj_t *canvas;
static lv_color_t *pv_buf;
static long long pv_last_stamp;

static int preview_refresh(void)
{
    if (!canvas || !pv_buf) return 0;

    FILE *sf = fopen(PV_STAMP, "r");
    if (!sf) return 0;
    long long st = 0;
    if (fscanf(sf, "%lld", &st) != 1) st = 0;
    fclose(sf);
    if (st == 0 || st == pv_last_stamp) return 0;

    FILE *f = fopen(PV_RAW, "rb");
    if (!f) return 0;
    static unsigned char rgb[PV_W * PV_H * 3];
    size_t n = fread(rgb, 1, sizeof rgb, f);
    int extra = (fgetc(f) != EOF);
    fclose(f);
    /* 必须精确是一帧，多一字节都说明生产者还在写，宁可不刷 */
    if (n != sizeof rgb || extra) return 0;

    for (int i = 0; i < PV_W * PV_H; i++)
        pv_buf[i] = lv_color_make(rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2]);
    lv_obj_invalidate(canvas);
    pv_last_stamp = st;
    return 1;
}
/* ---------------------------------------------------------------- helpers */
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

static lv_obj_t *mk_btn(lv_obj_t *p, int x, int y, int w, int h,
                        uint32_t bg, const char *txt, int px, uint32_t fg,
                        lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = mk_box(p, x, y, w, h, bg, LV_OPA_COVER, 0);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(b, lv_color_hex(0xffffff), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(b, (lv_opa_t)26, LV_STATE_PRESSED);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    lv_obj_t *l = mk_label(b, txt, px, fg, 0, 0);
    lv_obj_center(l);
    return b;
}

static void run_sh(const char *fmt, ...)
{
    char cmd[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(cmd, sizeof cmd, fmt, ap);
    va_end(ap);
    if (system(cmd) < 0) { /* best effort */ }
}

static void fmt_dur(char *out, size_t n, int secs)
{
    snprintf(out, n, "%02d:%02d", secs / 60, secs % 60);
}

/* ---------------------------------------------------------------- state */
enum { R_4K = 0, R_8K, R_8KWIDE, R_NRES };
static const int RES_W[R_NRES] = { 3840, 7680, 7680 };
static const int RES_H[R_NRES] = { 2160, 4320, 2160 };
static const char *RES_LBL[R_NRES] = { "4K", "8K", "8K宽" };

enum { F_24 = 0, F_25, F_30, F_NFPS };
static const int FPS_V[F_NFPS] = { 24, 25, 30 };
static const char *FPS_LBL[F_NFPS] = { "24", "25", "30" };

enum { Q_LOW = 0, Q_MID, Q_HIGH, Q_MAX, Q_NQ };
static const char *Q_LBL[Q_NQ] = { "较低", "一般", "较高", "原画" };
static const int Q_QI[Q_NQ] = { 20, 14, 6, 2 };
static const int Q_QP[Q_NQ] = { 22, 16, 8, 2 };

enum { E_AUTO = 0, E_MANUAL, E_NEXP };
static const char *EXP_LBL[E_NEXP] = { "自动", "手动" };

enum { L_AUTO = 0, L_100, L_200, L_400, L_800, L_1600, L_3200, L_DEBLUR, L_NISO };
static const char *ISO_LBL[L_NISO] = { "自动", "100", "200", "400", "800", "1600", "3200", "防拖影" };
static const int ISO_V[L_NISO] = { 0, 2, 3, 4, 5, 6, 7, 1 };

/* 锐度 / 对比度：实测只有这两个图像属性真正生效（+40% 级别），
 * 其余如 noise-reduction / saturation 实测无效或会崩，故不暴露。 */
enum { S_SOFT = 0, S_STD, S_SHARP, S_NSHARP };
static const char *SHARP_LBL[S_NSHARP] = { "柔和", "标准", "锐利" };
static const int   SHARP_V[S_NSHARP]   = { 0, 3, 6 };

enum { C_LOW = 0, C_MID, C_HIGH, C_NCONTRAST };
static const char *CONTRAST_LBL[C_NCONTRAST] = { "低", "中", "高" };
static const int   CONTRAST_V[C_NCONTRAST]   = { 0, 3, 6 };

static const int SHUTTER_NS[] = { 1000000000, 500000000, 250000000, 16666666,
                                  12500000, 8333333, 4166666, 2000000 };
static const char *SHUTTER_LBL[] = { "1s", "1/2", "1/4", "1/60", "1/80", "1/120", "1/240", "1/500" };
#define NSHUTTER ((int)(sizeof SHUTTER_NS / sizeof SHUTTER_NS[0]))

static int sel_res, sel_fps, sel_q, sel_exp = E_AUTO, sel_iso = L_AUTO, sel_shut = 3;
static int sel_sharp = S_STD, sel_contrast = C_MID;
static int recording, rec_elapsed;
static int pv_guard_tick;

static lv_obj_t *lbl_status, *lbl_time, *lbl_tc, *lbl_info, *lbl_disk;
static lv_obj_t *btn_rec, *lbl_rec;
static lv_obj_t *chip_res[R_NRES], *chip_fps[F_NFPS], *chip_q[Q_NQ];
static lv_obj_t *chip_exp[E_NEXP], *chip_iso[L_NISO], *chip_shut[NSHUTTER];
static lv_obj_t *chip_sharp[S_NSHARP], *chip_contrast[C_NCONTRAST];
static lv_obj_t *shut_row;

/* ---------------------------------------------------------------- painting */
static void paint_group(lv_obj_t **arr, int n, int sel)
{
    for (int i = 0; i < n; i++) {
        if (!arr[i]) continue;
        int on = (i == sel);
        lv_obj_set_style_bg_color(arr[i], lv_color_hex(on ? C_ACCENT : C_CARD), 0);
        lv_obj_t *l = lv_obj_get_child(arr[i], 0);
        if (l) lv_obj_set_style_text_color(l, lv_color_hex(on ? 0x1a0503 : C_TEXT), 0);
    }
}

static void paint_all(void)
{
    paint_group(chip_res, R_NRES, sel_res);
    paint_group(chip_fps, F_NFPS, sel_fps);
    paint_group(chip_q, Q_NQ, sel_q);
    paint_group(chip_exp, E_NEXP, sel_exp);
    paint_group(chip_iso, L_NISO, sel_iso);
    paint_group(chip_shut, NSHUTTER, sel_shut);
    paint_group(chip_sharp, S_NSHARP, sel_sharp);
    paint_group(chip_contrast, C_NCONTRAST, sel_contrast);
    if (shut_row) {
        if (sel_exp == E_MANUAL) lv_obj_clear_flag(shut_row, LV_OBJ_FLAG_HIDDEN);
        else                     lv_obj_add_flag(shut_row, LV_OBJ_FLAG_HIDDEN);
    }
}

/* ---------------------------------------------------------------- callbacks */
static void cb_res(lv_event_t *e) { if (recording) return;
    sel_res = (int)(intptr_t)lv_event_get_user_data(e); paint_all(); }
static void cb_fps(lv_event_t *e) { if (recording) return;
    sel_fps = (int)(intptr_t)lv_event_get_user_data(e); paint_all(); }
static void cb_q(lv_event_t *e)   { if (recording) return;
    sel_q = (int)(intptr_t)lv_event_get_user_data(e); paint_all(); }
static void cb_exp(lv_event_t *e) { sel_exp = (int)(intptr_t)lv_event_get_user_data(e); paint_all(); }
static void cb_iso(lv_event_t *e) { sel_iso = (int)(intptr_t)lv_event_get_user_data(e); paint_all(); }
static void cb_shut(lv_event_t *e) { sel_shut = (int)(intptr_t)lv_event_get_user_data(e); paint_all(); }
static void cb_sharp(lv_event_t *e) { if (recording) return;
    sel_sharp = (int)(intptr_t)lv_event_get_user_data(e); paint_all(); }
static void cb_contrast(lv_event_t *e) { if (recording) return;
    sel_contrast = (int)(intptr_t)lv_event_get_user_data(e); paint_all(); }

static void cb_rec(lv_event_t *e)
{
    (void)e;
    if (recording) {
        run_sh("nohup sh " SC_DIR "/rec-stop.sh >/dev/null 2>&1 &");
        recording = 0;
        rec_elapsed = 0;
        set_text(lbl_rec, "录制");
        lv_obj_set_style_bg_color(btn_rec, lv_color_hex(C_CARD), 0);
        set_text(lbl_status, "正在保存…");
        return;
    }
    run_sh("nohup sh " SC_DIR "/rec-start.sh %d %d %d %d %d %d %d %d %d >/dev/null 2>&1 &",
           RES_W[sel_res], RES_H[sel_res], FPS_V[sel_fps],
           Q_QI[sel_q], Q_QP[sel_q],
           (sel_exp == E_MANUAL) ? SHUTTER_NS[sel_shut] : 0,
           ISO_V[sel_iso],
           SHARP_V[sel_sharp], CONTRAST_V[sel_contrast]);
    recording = 1;
    rec_elapsed = 0;
    set_text(lbl_rec, "停止");
    lv_obj_set_style_bg_color(btn_rec, lv_color_hex(C_ACCENT), 0);
    set_text(lbl_status, "正在启动…");
}

static void cb_shot(lv_event_t *e)
{
    (void)e;
    run_sh("nohup sh " SC_DIR "/rec-shot.sh >/dev/null 2>&1 &");
    set_text(lbl_status, "已抓拍");
}

/* ---------------------------------------------------------------- status */
static void show_idle(void)
{
    set_text(lbl_status, "待机");
    set_text(lbl_tc, "00:00");
    char b[128];
    snprintf(b, sizeof b, "%dx%d · %dfps · %s · QP %d/%d",
             RES_W[sel_res], RES_H[sel_res], FPS_V[sel_fps],
             Q_LBL[sel_q], Q_QI[sel_q], Q_QP[sel_q]);
    set_text(lbl_info, b);
}

static uint32_t settle_tick;

static void poll_status(lv_timer_t *t)
{
    (void)t;
    preview_refresh();
    if (g_snap) { g_snap = 0; lvgl_port_snapshot("/tmp/reccam.bmp"); }

    /* 看护：预览进程不在且没在录像时，把它拉回来（每 8 次轮询检查一次） */
    /* 看护：只有确认"没有在录、也没有暂停标记"时才补拉预览。
     * 录制可能由脚本从外部触发，不能只信本进程的 recording 标志。 */
    if (!recording && access(PAUSE_FILE, F_OK) != 0 && (++pv_guard_tick % 8) == 0) {
        if (system("pgrep -f rec-preview >/dev/null 2>&1") != 0)
            run_sh("setsid sh " SC_DIR "/rec-preview.sh >>" SC_DIR "/reccam.log 2>&1 </dev/null &");
    }

    FILE *f = fopen(ST_FILE, "r");
    if (!f) { show_idle(); return; }
    char b[512];
    size_t n = fread(b, 1, sizeof b - 1, f);
    b[n] = 0;
    fclose(f);
    char *nl = strchr(b, '\n');
    if (nl) *nl = 0;

    if (!strncmp(b, "recording", 9)) {
        char sp[64] = "";
        if (sscanf(b + 10, "%63s", sp) == 1) {
            char tc[32];
            fmt_dur(tc, sizeof tc, rec_elapsed);
            set_text(lbl_tc, tc);
            if (recording) set_text(lbl_status, "● 录制中");
        }
    } else if (!strncmp(b, "done", 4)) {
        /* done|<path>|<bytes>|<fps>|<dur>|<mbps> */
        char path[200] = "", fps[32] = "", dur[48] = "", br[32] = "";
        long long sz = 0;
        if (sscanf(b + 5, "%199[^|]|%lld|%31[^|]|%47[^|]|%31[^|]",
                   path, &sz, fps, dur, br) >= 2) {
            const char *nm = strrchr(path, '/'); nm = nm ? nm + 1 : path;
            char msg[256];
            snprintf(msg, sizeof msg, "%s · %lldMB · %s · %s Mbps", nm, sz >> 20, dur, br);
            set_text(lbl_status, msg);
        }
        recording = 0;
        set_text(lbl_rec, "录制");
        lv_obj_set_style_bg_color(btn_rec, lv_color_hex(C_CARD), 0);
    } else if (!strncmp(b, "error", 5)) {
        const char *p = strchr(b, '|');
        set_text(lbl_status, p ? p + 1 : "出错");
        recording = 0;
        set_text(lbl_rec, "录制");
        lv_obj_set_style_bg_color(btn_rec, lv_color_hex(C_CARD), 0);
    } else {
        show_idle();
    }

    /* 完成或出错后 20 秒，状态栏自动回到待机，避免旧信息一直挂着 */
    if (!recording && !strncmp(b, "error", 5)) {
        settle_tick++;
        if (settle_tick > 50) {      /* 400ms * 50 = 20s */
            settle_tick = 0;
            show_idle();
        }
    } else {
        settle_tick = 0;
    }
}

static void tick_1s(lv_timer_t *t)
{
    (void)t;
    if (recording) {
        rec_elapsed++;
        char tc[32];
        fmt_dur(tc, sizeof tc, rec_elapsed);
        set_text(lbl_tc, tc);
    }
}

/* ---------------------------------------------------------------- layout */
static void build(void)
{
    lv_obj_t *s = lv_obj_create(NULL);
    lv_obj_remove_style_all(s);
    lv_obj_set_style_bg_color(s, lv_color_hex(C_BG), 0);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);

    /* ---- 取景器（左侧）---- */
    lv_obj_t *vf = mk_box(s, 0, 0, 470, 300, 0x0a0d12, LV_OPA_COVER, 0);
    pv_buf = lv_mem_alloc(PV_W * PV_H * sizeof(lv_color_t));
    if (pv_buf) {
        memset(pv_buf, 0, PV_W * PV_H * sizeof(lv_color_t));
        canvas = lv_canvas_create(vf);
        lv_canvas_set_buffer(canvas, pv_buf, PV_W, PV_H, LV_IMG_CF_TRUE_COLOR);
        lv_obj_set_pos(canvas, 0, 0);
    }
    lv_obj_set_style_border_width(vf, 1, 0);
    lv_obj_set_style_border_color(vf, lv_color_hex(C_LINE), 0);
    lbl_info = mk_label(vf, "7680x4320 · 30fps · 原画 · QP 2/2", 15, C_DIM, 14, 260);

    lv_obj_t *dot = mk_box(vf, 14, 14, 10, 10, C_ACCENT, LV_OPA_COVER, 0);
    (void)dot;
    lbl_tc = mk_label(vf, "00:00", 22, C_TEXT, 32, 8);
    lbl_status = mk_label(s, "待机", 14, C_DIM, 12, 306);

    /* ---- 右侧控制面板：参数多，做成可滚动 ---- */
    int px = 478, pw = SCR_W - px - 4;
    lv_obj_t *panel = lv_obj_create(s);
    lv_obj_remove_style_all(panel);
    lv_obj_set_pos(panel, px, 0);
    lv_obj_set_size(panel, pw, 324);
    lv_obj_set_style_bg_opa(panel, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(panel, 0, 0);
    lv_obj_set_scroll_dir(panel, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(panel, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_width(panel, 3, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_color(panel, lv_color_hex(0x3a4256), LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, LV_PART_SCROLLBAR);
    lv_obj_set_style_radius(panel, 0, LV_PART_SCROLLBAR);

    int py = 4;

    mk_label(panel, "分辨率", 13, C_DIM, 2, py); py += 17;
    for (int i = 0; i < R_NRES; i++)
        chip_res[i] = mk_btn(panel, i * 74, py, 68, 30, C_CARD, RES_LBL[i], 14,
                             C_TEXT, cb_res, (void *)(intptr_t)i);
    py += 36;

    mk_label(panel, "帧率", 13, C_DIM, 2, py); py += 17;
    for (int i = 0; i < F_NFPS; i++)
        chip_fps[i] = mk_btn(panel, i * 74, py, 68, 30, C_CARD, FPS_LBL[i], 14,
                             C_TEXT, cb_fps, (void *)(intptr_t)i);
    py += 36;

    mk_label(panel, "画质", 13, C_DIM, 2, py); py += 17;
    for (int i = 0; i < Q_NQ; i++)
        chip_q[i] = mk_btn(panel, i * 56, py, 52, 30, C_CARD, Q_LBL[i], 13,
                           C_TEXT, cb_q, (void *)(intptr_t)i);
    py += 36;

    mk_label(panel, "曝光", 13, C_DIM, 2, py); py += 17;
    for (int i = 0; i < E_NEXP; i++)
        chip_exp[i] = mk_btn(panel, i * 74, py, 68, 30, C_CARD, EXP_LBL[i], 14,
                             C_TEXT, cb_exp, (void *)(intptr_t)i);
    py += 36;

    /* 快门行（仅手动曝光时显示） */
    shut_row = lv_obj_create(panel);
    lv_obj_remove_style_all(shut_row);
    lv_obj_set_pos(shut_row, 0, py);
    lv_obj_set_size(shut_row, pw - 10, 30);
    lv_obj_clear_flag(shut_row, LV_OBJ_FLAG_SCROLLABLE);
    for (int i = 0; i < NSHUTTER; i++)
        chip_shut[i] = mk_btn(shut_row, i * 46, 0, 42, 28, C_CARD, SHUTTER_LBL[i],
                              12, C_TEXT, cb_shut, (void *)(intptr_t)i);
    py += 34;

    mk_label(panel, "ISO", 13, C_DIM, 2, py); py += 17;
    for (int i = 0; i < L_NISO; i++)
        chip_iso[i] = mk_btn(panel, (i % 4) * 56, py + (i / 4) * 32, 52, 28,
                             C_CARD, ISO_LBL[i], 12, C_TEXT, cb_iso,
                             (void *)(intptr_t)i);
    py += 64;

    mk_label(panel, "锐度", 13, C_DIM, 2, py); py += 17;
    for (int i = 0; i < S_NSHARP; i++)
        chip_sharp[i] = mk_btn(panel, i * 74, py, 68, 30, C_CARD, SHARP_LBL[i], 14,
                               C_TEXT, cb_sharp, (void *)(intptr_t)i);
    py += 36;

    mk_label(panel, "对比度", 13, C_DIM, 2, py); py += 17;
    for (int i = 0; i < C_NCONTRAST; i++)
        chip_contrast[i] = mk_btn(panel, i * 74, py, 68, 30, C_CARD, CONTRAST_LBL[i], 14,
                                  C_TEXT, cb_contrast, (void *)(intptr_t)i);
    py += 36;

    /* ---- 底部按钮 ---- */
    btn_rec = mk_btn(s, 12, 330, 140, 58, C_CARD, "录制", 20, C_TEXT, cb_rec, NULL);
    lv_obj_set_style_radius(btn_rec, 0, 0);
    lbl_rec = lv_obj_get_child(btn_rec, 0);

    mk_btn(s, 164, 330, 110, 58, C_CARD, "抓拍", 17, C_TEXT, cb_shot, NULL);
    lbl_disk = mk_label(s, "", 13, C_DIM, 290, 348);

    paint_all();
    show_idle();
    lv_scr_load(s);
}

/* ---------------------------------------------------------------- main */
int main(void)
{
    signal(SIGTERM, on_term);
    signal(SIGINT, on_term);
    signal(SIGUSR1, on_usr1);

    if (lvgl_port_init("rec-cam") != 0) {
        fprintf(stderr, "rec-cam: lvgl_port_init failed\n");
        return 1;
    }
    ui_font_init();
    build();

    lv_timer_create(poll_status, 400, NULL);
    lv_timer_create(tick_1s, 1000, NULL);

    while (g_run && lvgl_port_alive()) {
        uint32_t next = lv_timer_handler();
        lvgl_port_poll();
        if (next > 100) next = 100;
        if (next < 2)   next = 2;
        lvgl_port_wait(next);
    }
    return 0;
}
