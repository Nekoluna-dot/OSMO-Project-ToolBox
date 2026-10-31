/* 首页 —— 文字型仪表盘（不用卡片/磁贴）
 *
 * 版式：
 *   ┌ 状态栏：机型 · WLAN · 电量 · 时钟 ────────────────────────┐
 *   ├ 左侧：6 个导航行（索引号 + 中文 + 大写拉丁副标）───────────┤
 *   └ 右侧：三块读数（温度 / 主频 / 电量 USB），只用字重和细线分级 ┘
 *
 * 设计约束（见 kit.h）：纯黑底、无圆角、无阴影、无渐变；强调色只有琥珀，
 * 且只出现在索引号与分组下划线上。
 */
#include "ui.h"
#include "logic.h"
#include "ui_font.h"
#include "kit/kit.h"
#include "thermal.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/statvfs.h>

#define NAV_W   300
#define DATA_X  340
#define DATA_W  (K_W - DATA_X - K_PAD)

static lv_obj_t *home_scr;
static struct k_status sb;
static lv_obj_t *toast_box, *toast_lbl;
static lv_timer_t *toast_timer, *tick;

static lv_obj_t *v_cpu, *v_gpu, *v_bat;          /* 温度 */
static lv_obj_t *v_f0, *v_f1, *v_f2;             /* 三簇主频 */
static lv_obj_t *v_pct, *v_usb, *v_cur;          /* 电量 / USB / 电流 */
static lv_obj_t *v_store;                        /* SD 卡剩余 */
static int last_min;

/* ------------------------------ 导航 ------------------------------ */
struct entry { const char *idx; const char *title; const char *desc; int card; };
static const struct entry NAV[] = {
    { "01", "回到相机",   "", CARD_CAMERA   },
    { "02", "设置",       "", CARD_SETTINGS },
    { "03", "Chromium",   "", CARD_BROWSER  },
    { "04", "文件管理",   "", CARD_GALLERY  },
    { "05", "更多",       "", CARD_MORE     },
};
#define NNAV ((int)(sizeof NAV / sizeof NAV[0]))

static void nav_cb(lv_event_t *e)
{
    int card = (int)(intptr_t)lv_event_get_user_data(e);
    logic_card(card);
}

/* ------------------------------ 读数刷新 ------------------------------ */
/* 状态栏左边显示日期（原来放的是 ACTION 5 PRO，全英文） */
static const char *today_cn(void)
{
    static char buf[40];
    static int last_day = -1;
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    if (tm.tm_mday != last_day) {
        static const char *wd[] = { "周日", "周一", "周二", "周三", "周四", "周五", "周六" };
        last_day = tm.tm_mday;
        snprintf(buf, sizeof buf, "%d月%d日 %s", tm.tm_mon + 1, tm.tm_mday, wd[tm.tm_wday]);
    }
    return buf;
}

static void clock_update(void)
{
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    if (tm.tm_min == last_min) return;
    last_min = tm.tm_min;
    char b[16];
    snprintf(b, sizeof b, "%02d:%02d", tm.tm_hour, tm.tm_min);
    k_set(sb.clock, b);
}

/* 状态栏只放得下 "SSID 信号"，其余（IP 等）丢掉。
 * 不按固定字段切，而是"第一个词 + 最后一个词" —— 密码/SSID 里带空格也不会错位。 */
static void short_status(char *out, size_t n)
{
    const char *st = logic_wifi_status();
    if (!st || !*st) { snprintf(out, n, "WLAN —"); return; }

    char buf[128];
    snprintf(buf, sizeof buf, "%s", st);
    char *p = buf;
    if (!strncmp(p, "已连接", 9)) p += 9;          /* 去掉中文前缀 */
    while (*p == ' ') p++;
    if (!*p) { snprintf(out, n, "WLAN —"); return; }

    char *first = p;
    char *sp = strchr(first, ' ');
    if (sp) *sp = 0;

    char *last = strrchr(sp ? sp + 1 : first, ' ');
    if (sp) {
        char *tail = sp + 1;
        char *t = tail;
        char *save = tail;
        while ((t = strchr(t, ' ')) != NULL) { save = t + 1; t++; }
        last = save;
    }
    if (last && *last && strcmp(last, first))
        snprintf(out, n, "%s %s", first, last);
    else
        snprintf(out, n, "%s", first);
}

static void refresh(void)
{
    struct thermal th;
    thermal_read(&th);
    char b[32];

    snprintf(b, sizeof b, "%d", th.cpu / 1000);     k_set(v_cpu, b);
    snprintf(b, sizeof b, "%d", th.gpu / 1000);     k_set(v_gpu, b);
    snprintf(b, sizeof b, "%d", th.battery / 1000); k_set(v_bat, b);

    int khz[3] = { 0, 0, 0 };
    logic_cpu_freqs(khz, 3);
    snprintf(b, sizeof b, "%.2f", khz[0] / 1000000.0); k_set(v_f0, b);
    snprintf(b, sizeof b, "%.2f", khz[1] / 1000000.0); k_set(v_f1, b);
    snprintf(b, sizeof b, "%.2f", khz[2] / 1000000.0); k_set(v_f2, b);

    struct power p;
    logic_power_read(&p);
    snprintf(b, sizeof b, "%d", p.capacity);       k_set(v_pct, b);

    if (p.full)          k_set(v_usb, "已充满");
    else if (p.charging) k_set(v_usb, "充电中");
    else if (p.online)   k_set(v_usb, "已接入");
    else                 k_set(v_usb, "未接");

    snprintf(b, sizeof b, "%d", (int)(p.batt_ua / 1000));
    k_set(v_cur, b);

    char w[64];
    short_status(w, sizeof w);
    k_set(sb.wifi, w);

    snprintf(b, sizeof b, "%d%%", p.capacity);
    k_set(sb.bat, b);

    /* SD 卡剩余：录像是写这张卡的，比什么都该看得到 */
    struct statvfs vfs;
    if (statvfs("/mnt/media_rw/emulated", &vfs) == 0) {
        double free_gb = (double)vfs.f_bavail * vfs.f_frsize / (1024.0 * 1024 * 1024);
        double tot_gb  = (double)vfs.f_blocks * vfs.f_frsize / (1024.0 * 1024 * 1024);
        snprintf(b, sizeof b, "%.1f / %.0f GB", free_gb, tot_gb);
        k_set(v_store, b);
    } else {
        k_set(v_store, "未挂载");
    }
}

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    static int n;
    clock_update();
    refresh();
    /* 重启后 wpa_supplicant 可能还没起来，首帧会显示"未连接"；
     * 每 15 秒重新问一次状态脚本，自己会纠正回来。 */
    if (++n % 15 == 0) logic_wifi_status_refresh();
}

/* ------------------------------ toast ------------------------------ */
static void toast_hide_done(lv_anim_t *a) { (void)a; lv_obj_add_flag(toast_box, LV_OBJ_FLAG_HIDDEN); }
static void toast_y_cb(void *o, int32_t v) { lv_obj_set_y((lv_obj_t *)o, v); }
static void toast_opa_cb(void *o, int32_t v) { lv_obj_set_style_opa((lv_obj_t *)o, (lv_opa_t)v, 0); }

static void toast_hide(lv_timer_t *t)
{
    (void)t;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, toast_box);
    lv_anim_set_values(&a, 0, 60);
    lv_anim_set_time(&a, 220);
    lv_anim_set_exec_cb(&a, toast_y_cb);
    lv_anim_set_ready_cb(&a, toast_hide_done);
    lv_anim_start(&a);
    lv_anim_init(&a);
    lv_anim_set_var(&a, toast_box);
    lv_anim_set_values(&a, 255, 0);
    lv_anim_set_time(&a, 220);
    lv_anim_set_exec_cb(&a, toast_opa_cb);
    lv_anim_start(&a);
}

void ui_toast_ex(const char *msg, uint32_t bg)
{
    if (!toast_box) return;
    lv_label_set_text(toast_lbl, msg);
    lv_obj_set_style_bg_color(toast_box, lv_color_hex(bg), 0);
    lv_obj_set_style_opa(toast_box, LV_OPA_COVER, 0);
    lv_obj_set_y(toast_box, K_H - 64);
    lv_obj_clear_flag(toast_box, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(toast_box);
    if (toast_timer) { lv_timer_del(toast_timer); toast_timer = NULL; }
    toast_timer = lv_timer_create(toast_hide, 1800, NULL);
}

void ui_toast(const char *msg) { ui_toast_ex(msg, K_ACCENT); }

static void make_toast(void)
{
    /* toast 是唯一"有底色"的元素：它要盖住内容，并在一秒后自己消失 */
    toast_box = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(toast_box);
    lv_obj_set_size(toast_box, 360, 38);
    lv_obj_set_pos(toast_box, (K_W - 360) / 2, K_H - 64);
    lv_obj_set_style_radius(toast_box, K_R_MD, 0);
    lv_obj_set_style_bg_opa(toast_box, LV_OPA_COVER, 0);
    lv_obj_clear_flag(toast_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(toast_box, LV_OBJ_FLAG_CLICKABLE);
    toast_lbl = lv_label_create(toast_box);
    lv_obj_set_style_text_font(toast_lbl, ui_font(16), 0);
    lv_obj_set_style_text_color(toast_lbl, lv_color_hex(0x0a0a0a), 0);
    lv_obj_center(toast_lbl);
    lv_obj_add_flag(toast_box, LV_OBJ_FLAG_HIDDEN);
}

/* ------------------------------ 构建 ------------------------------ */
lv_obj_t *ui_home_screen(void) { return home_scr; }

void ui_debug_dump(void)
{
    fprintf(stderr, "ui: anim=%d\n", (int)lv_anim_count_running());
}

static void build_data_panel(void)
{
    int y = K_STATUSBAR + 18;

    /* ---- 温度：三列读数，靠留白分开，不加框 ---- */
    k_group(home_scr, DATA_X, y, "温度");
    y += 34;
    v_cpu = k_readout(home_scr, DATA_X, y, 100, "CPU", "°C");
    v_gpu = k_readout(home_scr, DATA_X + 118, y, 100, "GPU", "°C");
    v_bat = k_readout(home_scr, DATA_X + 236, y, 100, "电池", "°C");
    y += 84;
    k_rule(home_scr, DATA_X, y, DATA_W, K_LINE);

    /* ---- 主频：一行三个数 ---- */
    y += 16;
    k_group(home_scr, DATA_X, y, "主频");
    y += 32;
    v_f0 = k_label(home_scr, "—", k_num(K_FS_NUM), K_INK, DATA_X, y);
    v_f1 = k_label(home_scr, "—", k_num(K_FS_NUM), K_INK, DATA_X + 96, y);
    v_f2 = k_label(home_scr, "—", k_num(K_FS_NUM), K_INK, DATA_X + 192, y);
    k_label(home_scr, "小·中·大核", k_font(K_FS_META), K_FAINT, DATA_X + 262, y + 8);
    y += 40;
    k_rule(home_scr, DATA_X, y, DATA_W, K_LINE);

    /* ---- 电量 / USB / 电流 ---- */
    y += 12;
    k_label(home_scr, "电量", k_font(K_FS_META), K_FAINT, DATA_X, y);
    v_pct = k_label(home_scr, "—", k_num(K_FS_NUM_BIG), K_INK, DATA_X, y + 16);
    k_label(home_scr, "%", k_font(K_FS_META), K_FAINT, DATA_X + 52, y + 34);

    k_label(home_scr, "USB", k_font(K_FS_META), K_FAINT, DATA_X + 130, y + 4);
    v_usb = k_label(home_scr, "—", k_font(K_FS_LABEL), K_INK2, DATA_X + 130, y + 22);

    k_label(home_scr, "电流 mA", k_font(K_FS_META), K_FAINT, DATA_X + 236, y + 4);
    v_cur = k_label(home_scr, "—", k_num(K_FS_LABEL), K_INK2, DATA_X + 236, y + 22);

    /* ---- 存储（占满右栏底部，不空着） ---- */
    y += 74;
    k_rule(home_scr, DATA_X, y, DATA_W, K_LINE);
    y += 12;
    k_label(home_scr, "存储", k_font(K_FS_META), K_FAINT, DATA_X, y);
    v_store = k_label(home_scr, "—", k_num(K_FS_LABEL), K_INK2, DATA_X + 150, y - 2);
}

static void build_nav(void)
{
    lv_obj_t *pane = k_pane(home_scr, K_PAD, K_STATUSBAR + 14, NAV_W, K_H - K_STATUSBAR - 20, 1);
    for (int i = 0; i < NNAV; i++)
        k_nav_row(pane, i * K_ROW_H, NAV_W, NAV[i].idx, NAV[i].title,
                  NAV[i].desc, i == 0, nav_cb, (void *)(intptr_t)NAV[i].card);

    /* 左栏与右栏之间一条竖向细线，替代"卡片边界" */
    lv_obj_t *sep = k_rule(home_scr, K_PAD + NAV_W + 6, K_STATUSBAR + 14, 1, K_LINE);
    lv_obj_set_height(sep, K_H - K_STATUSBAR - 40);
}

void ui_create(void)
{
    home_scr = lv_obj_create(NULL);
    lv_obj_remove_style_all(home_scr);
    lv_obj_set_style_bg_color(home_scr, lv_color_hex(K_BG), 0);
    lv_obj_set_style_bg_opa(home_scr, LV_OPA_COVER, 0);

    k_statusbar(home_scr, today_cn(), &sb);
    k_rule(home_scr, 0, K_STATUSBAR - 1, K_W, K_LINE);

    build_nav();
    build_data_panel();
    make_toast();

    clock_update();
    logic_wifi_status_refresh();   /* 首帧就要有网络状态，别等进 WiFi 页 */
    refresh();
    tick = lv_timer_create(tick_cb, 1000, NULL);
    (void)tick;

    lv_scr_load(home_scr);
}
