/* ui_debug.c — 调试浮层（FPS / CPU）
 *
 * 为什么单独一层：这两个数字是给开发看的，不能混进任何业务页面。放在
 * lv_layer_top() 上，切屏时它不会被带走，也不吃页面布局。
 *
 * 数字口径（别糊弄自己）：
 *   FPS = lvgl_port_frames() 的增量 —— 真正 blit 到 shm 的整帧数，
 *         不是 lv_timer_handler 的调用频率。
 *   CPU = /proc/self/stat 的 utime+stime 增量 / 墙钟，HZ=100。
 */
#include "ui_debug.h"
#include "ui_font.h"
#include "lvgl_port.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEBUG_CFG  "/mnt/media_rw/emulated/StoryCam/debug-ui.cfg"
#define OV_W       142
#define OV_H       56
#define OV_PAD     7
#define OV_PERIOD  500          /* ms */

static lv_obj_t *ov;            /* 浮层容器（layer_top 上） */
static lv_obj_t *ov_l1, *ov_l2;
static lv_timer_t *ov_timer;
static int ov_on;

static uint32_t last_frames;
static uint64_t last_ticks;
static uint32_t last_ms;

/* /proc/self/stat 的 utime+stime（单位：jiffies，HZ=100） */
static uint64_t self_ticks(void)
{
    char buf[1024];
    FILE *f = fopen("/proc/self/stat", "r");
    if (!f) return 0;
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;

    /* comm 字段可能含空格/括号，所以从最后一个 ')' 之后再切 */
    char *p = strrchr(buf, ')');
    if (!p) return 0;
    unsigned long ut = 0, st = 0;
    int idx = 0;
    for (char *tok = strtok(p + 1, " "); tok; tok = strtok(NULL, " ")) {
        idx++;                       /* 1 = state，12 = utime，13 = stime */
        if (idx == 12) ut = strtoul(tok, NULL, 10);
        if (idx == 13) st = strtoul(tok, NULL, 10);
        if (idx >= 13) break;
    }
    return (uint64_t)ut + st;
}

static void ov_update(lv_timer_t *t)
{
    (void)t;
    uint32_t now = lv_tick_get();
    uint32_t dt = now - last_ms;
    if (dt < 50) return;             /* 刚建好/刚打开：这一拍不够算 */

    uint32_t fr = lvgl_port_frames();
    uint64_t tk = self_ticks();

    uint32_t df = fr - last_frames;
    uint64_t dk = (tk >= last_ticks) ? tk - last_ticks : 0;

    unsigned fps10 = (unsigned)((uint64_t)df * 10000 / dt);   /* FPS × 10 */
    unsigned cpu   = (unsigned)(dk * 1000 / dt);              /* CPU % */
    if (cpu > 999) cpu = 999;

    char b[64];
    snprintf(b, sizeof b, "FPS %u.%u", fps10 / 10, fps10 % 10);
    lv_label_set_text(ov_l1, b);
    snprintf(b, sizeof b, "CPU %u%%", cpu);
    lv_label_set_text(ov_l2, b);

    last_frames = fr;
    last_ticks = tk;
    last_ms = now;
}

static void ov_build(void)
{
    if (ov) return;
    ov = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(ov);
    lv_obj_set_size(ov, OV_W, OV_H);
    lv_obj_align(ov, LV_ALIGN_TOP_RIGHT, -8, 36);
    lv_obj_set_style_bg_color(ov, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(ov, (lv_opa_t)150, 0);
    lv_obj_set_style_border_width(ov, 1, 0);
    lv_obj_set_style_border_color(ov, lv_color_hex(0x38383A), 0);
    lv_obj_set_style_radius(ov, 8, 0);
    lv_obj_set_style_pad_all(ov, 0, 0);
    lv_obj_clear_flag(ov, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(ov, LV_OBJ_FLAG_CLICKABLE);   /* 别吃掉下面的点击 */

    /* 标签用等宽感的拉丁字体，数字跳动时不会左右抖 */
    ov_l1 = lv_label_create(ov);
    lv_obj_set_style_text_font(ov_l1, ui_font_latin(15), 0);
    lv_obj_set_style_text_color(ov_l1, lv_color_hex(0x34C759), 0);
    lv_obj_set_pos(ov_l1, OV_PAD, 6);

    ov_l2 = lv_label_create(ov);
    lv_obj_set_style_text_font(ov_l2, ui_font_latin(15), 0);
    lv_obj_set_style_text_color(ov_l2, lv_color_hex(0x0A84FF), 0);
    lv_obj_set_pos(ov_l2, OV_PAD, 6 + lv_font_get_line_height(ui_font_latin(15)) + 2);

    lv_label_set_text(ov_l1, "FPS --");
    lv_label_set_text(ov_l2, "CPU --%");
    lv_obj_add_flag(ov, LV_OBJ_FLAG_HIDDEN);
}

/* ------------------------------ 对外 ------------------------------ */
int ui_debug_enabled(void) { return ov_on; }

void ui_debug_set(int on)
{
    ov_on = on ? 1 : 0;
    ov_build();
    if (ov_on) {
        last_frames = lvgl_port_frames();
        last_ticks = self_ticks();
        last_ms = lv_tick_get();
        lv_obj_clear_flag(ov, LV_OBJ_FLAG_HIDDEN);
        if (!ov_timer) ov_timer = lv_timer_create(ov_update, OV_PERIOD, NULL);
    } else {
        if (ov) lv_obj_add_flag(ov, LV_OBJ_FLAG_HIDDEN);
        if (ov_timer) { lv_timer_del(ov_timer); ov_timer = NULL; }
    }

    FILE *f = fopen(DEBUG_CFG, "w");
    if (f) {
        fputs(ov_on ? "on\n" : "off\n", f);
        fclose(f);
    }
}

void ui_debug_init(void)
{
    ov_build();
    int on = 0;
    FILE *f = fopen(DEBUG_CFG, "r");
    if (f) {
        char b[16] = {0};
        if (fgets(b, sizeof b, f) && b[0] == 'o' && b[1] == 'n') on = 1;
        fclose(f);
    }
    if (on) ui_debug_set(1);
}
