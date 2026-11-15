/* Android subsystem page: CPU core mask and governor, then one-shot handoff. */
#include "ui.h"
#include "logic.h"
#include "logic_ext.h"
#include "ui_android.h"
#include "kit/kit.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define SC "/mnt/media_rw/emulated/StoryCam"
static lv_obj_t *main_page, *cpu_page, *details, *values[2], *core_buttons[8];
static lv_timer_t *timer;
static int mask_value = 255;

static void refresh(lv_timer_t *t)
{
    (void)t;
    if (!main_page) return;
    char buf[768] = "Android 启动入口未安装", line[256];
    char gov[64] = "--", available[320] = "";
    int mask = 255;
    if (access("/data/Action5Android/boot-control.py", F_OK) == 0) {
        FILE *f = popen("sh " SC "/android-control.sh status 2>/dev/null", "r");
        if (f) {
            buf[0] = 0;
            while (fgets(line, sizeof line, f)) {
                if (!strncmp(line, "mask=", 5)) mask = atoi(line + 5);
                else if (!strncmp(line, "governor=", 9)) {
                    snprintf(gov, sizeof gov, "%s", line + 9);
                    gov[strcspn(gov, "\r\n")] = 0;
                } else if (!strncmp(line, "available=", 10)) {
                    snprintf(available, sizeof available, "%s", line + 10);
                    available[strcspn(available, "\r\n")] = 0;
                }
                if (strlen(buf) + strlen(line) < sizeof buf) strcat(buf, line);
            }
            pclose(f);
        }
    }
    mask_value = mask;
    if (values[0]) k_set(values[0], gov);
    if (values[1]) k_set(values[1], available);
    for (int i = 0; i < 8; i++) if (core_buttons[i]) {
        char title[64];
        snprintf(title, sizeof title, "CPU%d  %s", i, mask_value & (1 << i) ? "开启" : "关闭");
        k_set(lv_obj_get_child(core_buttons[i], 0), title);
    }
    if (details) k_set(details, buf);
}
static void back_subsystem(lv_event_t *e) { (void)e; ui_show_subsystem(); }
static void open_cpu(lv_event_t *e) { (void)e; refresh(NULL); k_nav(cpu_page); }
static void back_android(lv_event_t *e) { (void)e; k_nav_back(main_page); }
static void start(lv_event_t *e)
{
    (void)e;
    if (access("/data/Action5Android/boot-control.py", F_OK) != 0) {
        ui_toast("Android 启动入口未安装"); return;
    }
    logic_ext_shell_async("sh " SC "/android-control.sh start");
    ui_toast("正在切换到 Android…");
}
static void governor(lv_event_t *e) { (void)e; logic_ext_shell_async("sh " SC "/android-control.sh governor cycle"); }
static void toggle(lv_event_t *e)
{
    int n = (int)(intptr_t)lv_event_get_user_data(e);
    if (!n) { ui_toast("CPU0 必须保持开启"); return; }
    logic_ext_shell_async("sh " SC "/android-control.sh toggle %d", n);
}
void ui_show_android(void)
{
    if (!main_page) {
        main_page = k_screen("Android", back_subsystem, NULL, NULL, NULL);
        k_button(main_page, 18, 78, 200, "启动 Android", start, NULL);
        k_button(main_page, 242, 78, 200, "CPU 设置", open_cpu, NULL);
        details = k_label(main_page, "", k_font(13), K_INK2, 18, 126);
        lv_obj_set_width(details, 676);
        k_label(main_page, "一次性切换；失败时由 Android 启动保护重启回原系统。\n默认不自动进入 Android；CPU0 不可关闭。", k_font(14), K_DIM, 18, 275);

        cpu_page = k_screen("Android · CPU", back_android, NULL, NULL, NULL);
        k_list_row(cpu_page, 66, 676, "调度器（点击切换可用项）", NULL, governor, NULL);
        values[0] = k_label(cpu_page, "", k_font(18), K_ACCENT, 535, 79);
        values[1] = k_label(cpu_page, "", k_font(12), K_DIM, 18, 108);
        lv_obj_set_width(values[1], 676);
        for (int i = 0; i < 8; i++)
            core_buttons[i] = k_button(cpu_page, 18 + (i % 4) * 170, 145 + (i / 4) * 65, 158, "", toggle, (void *)(intptr_t)i);
        k_label(cpu_page, "CPU0 始终开启；配置写入媒体区，启动前应用。\n不修改温控、电压或频率上限。", k_font(14), K_DIM, 18, 300);
        timer = lv_timer_create(refresh, 2000, NULL);
    }
    refresh(NULL);
    k_nav(main_page);
}
