/* Bluetooth page: BSA scan/pair plus audio-output selection.
 * Vendor BSA audio source is unavailable on this firmware; the page never
 * claims a paired device is an active audio output. */
#include "ui.h"
#include "logic_ext.h"
#include "kit/kit.h"
#include "ui_font.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define SC "/mnt/media_rw/emulated/StoryCam"
#define BT_ROWS 4
static lv_obj_t *page, *status, *audio_btn, *rows[BT_ROWS];
static char addr[BT_ROWS][18];
static int row_count;
static unsigned last_scan_rc = 0xffffffff;

static void set(lv_obj_t *l, const char *text)
{
    if (l && strcmp(lv_label_get_text(l), text)) lv_label_set_text(l, text);
}

static void back_cb(lv_event_t *e) { (void)e; k_rev(); ui_show_settings(); }

static void audio_refresh(void)
{
    char buf[160] = "音频输出";
    FILE *f = popen("sh " SC "/bt-ui.sh audio-status 2>/dev/null", "r");
    if (f) {
        char name[96];
        if (fgets(name, sizeof name, f)) {
            name[strcspn(name, "\r\n")] = 0;
            snprintf(buf, sizeof buf, "音频输出：%.72s", name);
        }
        pclose(f);
    }
    set(lv_obj_get_child(audio_btn, 0), buf);
}

static void audio_cb(lv_event_t *e)
{
    (void)e;
    logic_ext_shell_async("sh " SC "/bt-ui.sh audio-next");
    ui_toast("正在切换音频输出");
}

static void pair_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= row_count) return;
    logic_ext_shell_async("sh " SC "/bt-ui.sh pair %s", addr[i]);
    set(status, "配对请求已发出；请在耳机上确认");
}

static void scan_cb(lv_event_t *e)
{
    (void)e;
    unlink("/tmp/storycam-bt/scan.rc");
    unlink("/tmp/storycam-bt/scan.txt");
    last_scan_rc = 0xfffffffe;
    set(status, "正在扫描附近设备…");
    logic_ext_shell_async("sh " SC "/bt-ui.sh scan");
}

static void load_rows(void)
{
    char line[320];
    FILE *f = fopen("/tmp/storycam-bt/scan.txt", "r");
    row_count = 0;
    if (f) {
        while (row_count < BT_ROWS && fgets(line, sizeof line, f)) {
            char *bar = strchr(line, '|');
            if (!bar) continue;
            *bar++ = 0;
            line[strcspn(line, "\r\n")] = 0;
            bar[strcspn(bar, "\r\n")] = 0;
            if (strlen(bar) != 17) continue;
            snprintf(addr[row_count], sizeof addr[0], "%s", bar);
            set(lv_obj_get_child(rows[row_count], 0), line[0] ? line : "未命名设备");
            set(lv_obj_get_child(rows[row_count], 1), bar);
            lv_obj_clear_flag(rows[row_count], LV_OBJ_FLAG_HIDDEN);
            row_count++;
        }
        fclose(f);
    }
    for (int i = row_count; i < BT_ROWS; i++) lv_obj_add_flag(rows[i], LV_OBJ_FLAG_HIDDEN);
}

static void refresh_cb(lv_timer_t *t)
{
    (void)t;
    if (lv_scr_act() != page) return;
    FILE *f = fopen("/tmp/storycam-bt/scan.rc", "r");
    if (f) {
        unsigned rc = 99;
        if (fscanf(f, "%u", &rc) != 1) rc = 99;
        fclose(f);
        if (rc != last_scan_rc) {
            last_scan_rc = rc;
            load_rows();
            char b[64];
            if (rc == 0) snprintf(b, sizeof b, "发现 %d 个设备；点击设备配对", row_count);
            else snprintf(b, sizeof b, "扫描失败；请先启用相机蓝牙");
            set(status, b);
        }
    }
    f = fopen("/tmp/storycam-bt/pair.txt", "r");
    if (f) {
        char line[160];
        if (fgets(line, sizeof line, f)) {
            line[strcspn(line, "\r\n")] = 0;
            if (line[0]) set(status, line);
        }
        fclose(f);
    }
    static int ticks;
    if (++ticks >= 2) { ticks = 0; audio_refresh(); }
}

void ui_show_bluetooth(void)
{
    if (!page) {
        page = k_screen("蓝牙", back_cb, NULL, NULL, NULL);
        status = k_label(page, "使用相机蓝牙服务；先打开相机蓝牙。", k_font(14), K_DIM, K_PAD, 68);
        lv_obj_set_width(status, K_W - K_PAD * 2);
        lv_label_set_long_mode(status, LV_LABEL_LONG_WRAP);
        k_button(page, K_PAD, 104, 190, "扫描附近设备", scan_cb, NULL);
        audio_btn = k_button(page, K_PAD + 204, 104, 306, "音频输出", audio_cb, NULL);
        for (int i = 0; i < BT_ROWS; i++)
            rows[i] = k_list_row(page, 150 + i * K_ROW_H, K_W - K_PAD * 2, " ", " ", pair_cb,
                                 (void *)(intptr_t)i);
        for (int i = 0; i < BT_ROWS; i++) lv_obj_add_flag(rows[i], LV_OBJ_FLAG_HIDDEN);
        k_label(page, "配对后需在设备端确认。当前固件的蓝牙音频输出后端不可用；\n音频输出菜单只切换系统已有输出，不会把配对误报为已出声。",
                k_font(12), K_FAINT, K_PAD, 368);
        lv_timer_create(refresh_cb, 1000, NULL);
    }
    audio_refresh();
    k_nav(page);
}
