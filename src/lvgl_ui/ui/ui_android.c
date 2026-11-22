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
static lv_obj_t *main_page, *cpu_page, *storage_page, *details, *values[2], *core_buttons[8];
static lv_obj_t *storage_location, *storage_size, *size_input;
static lv_timer_t *timer;
static int mask_value = 255;
static int current_mib = 12288;

static void refresh(lv_timer_t *t)
{
    (void)t;
    if (!main_page) return;
    char buf[768] = "Android 启动入口未安装", line[256];
    char gov[64] = "--", available[320] = "";
    char loc[64] = "--", img_size[96] = "--";
    int mask = 255;
    if (access("/data/Action5Android/boot-control.py", F_OK) == 0) {
        FILE *f = popen("sh " SC "/android-control.sh status 2>/dev/null", "r");
        if (f) {
            buf[0] = 0;
            while (fgets(line, sizeof line, f)) {
                if (!strncmp(line, "mask=", 5)) mask = atoi(line + 5);
                else if (!strncmp(line, "location=", 9)) {
                    snprintf(loc, sizeof loc, "%s", line + 9);
                    loc[strcspn(loc, "\r\n")] = 0;
                } else if (!strncmp(line, "size_mib=", 9)) {
                    current_mib = atoi(line + 9);
                    snprintf(img_size, sizeof img_size, "%s MiB", line + 9);
                    img_size[strcspn(img_size, "\r\n")] = 0;
                } else if (!strncmp(line, "used_mib=", 9)) {
                    snprintf(img_size + strlen(img_size), sizeof img_size - strlen(img_size),
                             "  已用 %s MiB", line + 9);
                    img_size[strcspn(img_size, "\r\n")] = 0;
                } else if (!strncmp(line, "min_mib=", 8)) {
                    snprintf(img_size + strlen(img_size), sizeof img_size - strlen(img_size),
                             "  最小可缩 %s MiB", line + 8);
                    img_size[strcspn(img_size, "\r\n")] = 0;
                } else if (!strncmp(line, "governor=", 9)) {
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
    if (storage_location) k_set(storage_location, loc);
    if (storage_size) k_set(storage_size, img_size);
}
static void back_subsystem(lv_event_t *e) { (void)e; ui_show_subsystem(); }
static void open_cpu(lv_event_t *e) { (void)e; refresh(NULL); k_nav(cpu_page); }
static void open_storage(lv_event_t *e) {
    (void)e; refresh(NULL);
    char value[32]; snprintf(value, sizeof value, "%d", current_mib);
    lv_textarea_set_text(size_input, value);
    k_nav(storage_page);
}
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
static void migrate(lv_event_t *e)
{
    (void)e;
    logic_ext_shell_async("sh " SC "/android-control.sh migrate");
    ui_toast("迁移已提交；等待校验/复制完成，勿断电");
}
static void resize_image(lv_event_t *e)
{
    (void)e;
    const char *v = lv_textarea_get_text(size_input);
    if (!*v || strspn(v, "0123456789") != strlen(v)) { ui_toast("请输入 MiB 整数"); return; }
    unsigned long mib = strtoul(v, NULL, 10);
    if (mib < 512 || mib > 1048576) { ui_toast("范围：512–1048576 MiB"); return; }
    logic_ext_shell_async("sh " SC "/android-control.sh resize %lu", mib);
    if (mib < (unsigned long)current_mib)
        ui_toast("缩容已提交；不会低于已用空间，勿断电");
    else
        ui_toast("扩容已提交；勿断电");
}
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
        storage_page = k_screen("Android 存储", back_android, NULL, NULL, NULL);
        k_label(storage_page, "镜像位置", k_font(15), K_DIM, 18, 72);
        storage_location = k_label(storage_page, "--", k_font(20), K_ACCENT, 180, 70);
        k_label(storage_page, "镜像 / 已用 / 最小可缩", k_font(15), K_DIM, 18, 108);
        storage_size = k_label(storage_page, "--", k_font(14), K_ACCENT, 18, 132);
        lv_obj_set_width(storage_size, 676);
        k_button(storage_page, 18, 170, 210, "迁移到另一存储", migrate, NULL);
        k_label(storage_page, "调整大小（MiB，可缩容，不能低于已用空间）", k_font(14), K_DIM, 18, 230);
        size_input = lv_textarea_create(storage_page);
        lv_obj_set_pos(size_input, 18, 255); lv_obj_set_size(size_input, 300, 45);
        lv_textarea_set_one_line(size_input, true); lv_textarea_set_accepted_chars(size_input, "0123456789");
        lv_textarea_set_max_length(size_input, 7); lv_textarea_set_text(size_input, "12288");
        k_button(storage_page, 340, 255, 180, "调整大小", resize_image, NULL);
        k_label(storage_page, "迁移会复制并校验镜像；缩容前先检查已用空间。操作期间勿断电。", k_font(13), K_DIM, 18, 315);
        timer = lv_timer_create(refresh, 2000, NULL);
    }
    refresh(NULL);
    k_nav(main_page);
}
