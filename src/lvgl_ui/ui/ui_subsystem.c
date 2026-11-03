/* Experimental Debian pages, using the same kit tokens as the LVGL desktop. */
#include "ui.h"
#include "logic.h"
#include "logic_ext.h"
#include "kit/kit.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define SC "/mnt/media_rw/emulated/StoryCam"
static lv_obj_t *pages[4], *details, *values[4], *migration;
static lv_timer_t *timer;
static const char *keys[] = {"cores", "governor", "mhz", "swap"};

static void refresh(lv_timer_t *t)
{
    if (t && lv_scr_act() != pages[0] && lv_scr_act() != pages[1] && lv_scr_act() != pages[2] && lv_scr_act() != pages[3]) return;
    char buf[1024] = "未安装：请在电脑运行 install-debian.py", line[256];
    if (access(SC "/debian-enabled", F_OK) == 0) {
        FILE *f = popen("sh " SC "/debian-control.sh status 2>/dev/null", "r");
        if (f) {
            buf[0] = 0;
            while (fgets(line, sizeof line, f)) {
                if (strlen(buf) + strlen(line) < sizeof buf) strcat(buf, line);
                for (int i = 0; i < 4; i++) {
                    size_t n = strlen(keys[i]);
                    if (!strncmp(line, keys[i], n) && line[n] == '=') {
                        char *v = line + n + 1; v[strcspn(v, "\r\n")] = 0;
                        if (values[i]) k_set(values[i], v);
                    }
                }
            }
            pclose(f);
        }
    }
    if (details) k_set(details, buf);
    if (migration) k_set(migration, buf);
}
static void home(lv_event_t *e) { (void)e; k_rev(); ui_show_home(); }
static void list(lv_event_t *e) { (void)e; k_nav_back(pages[0]); }
static void debian(lv_event_t *e) { (void)e; refresh(NULL); k_nav(pages[1]); }
static void back_debian(lv_event_t *e) { (void)e; k_nav_back(pages[1]); }
static void settings(lv_event_t *e) { (void)e; refresh(NULL); k_nav(pages[2]); }
static void migrate_page(lv_event_t *e) { (void)e; refresh(NULL); k_nav(pages[3]); }
static void cycle(lv_event_t *e)
{
    const char *key = lv_event_get_user_data(e);
    logic_ext_shell_async("sh " SC "/debian-control.sh cycle %s", key);
}
static void migrate(lv_event_t *e)
{
    (void)e;
    logic_ext_shell_async("sh " SC "/debian-control.sh migrate");
    ui_toast("迁移已提交，请勿断电或拔卡");
}
static void start(lv_event_t *e)
{
    (void)e;
    if (access(SC "/debian-enabled", F_OK) != 0) { ui_toast("请先安装实验性 Debian"); return; }
    logic_debian_start();
}
void ui_show_subsystem(void)
{
    if (!pages[0]) {
        pages[0] = k_screen("子系统 · 实验性", home, NULL, NULL, NULL);
        k_list_row(pages[0], 86, 676, "Debian", "原生 ARM64 · 独立 16 GiB Linux 文件系统", debian, NULL);
        k_label(pages[0], "共享相机内核，不是安全沙箱。仅安装可信 rootfs。", k_font(15), K_DIM, 18, 180);
        pages[1] = k_screen("Debian", list, NULL, NULL, NULL);
        k_button(pages[1], 18, 80, 200, "启动", start, NULL);
        k_button(pages[1], 242, 80, 200, "设置", settings, NULL);
        k_button(pages[1], 466, 80, 200, "迁移", migrate_page, NULL);
        details = k_label(pages[1], "", k_font(14), K_INK2, 18, 140);
        lv_obj_set_width(details, 676);
        pages[2] = k_screen("Debian 设置", back_debian, NULL, NULL, NULL);
        const char *names[] = {"核心配置", "调度策略", "最高频率 (MHz，0=不限)", "Swap (GiB)"};
        for (int i = 0; i < 4; i++) {
            k_list_row(pages[2], 75 + i * 57, 676, names[i], NULL, cycle, (void *)keys[i]);
            values[i] = k_label(pages[2], "", k_font(18), K_ACCENT, 520, 88 + i * 57);
        }
        k_label(pages[2], "下次启动生效；退出恢复原配置。all 保留当前在线核心。", k_font(14), K_DIM, 18, 325);
        pages[3] = k_screen("迁移 Debian", back_debian, NULL, NULL, NULL);
        k_label(pages[3], "在 SD 卡与内置媒体间迁移，仅处理新建的 StoryCam 镜像。\n完整复制并校验后才切换，空间不足或运行中拒绝迁移。\n可能需要数分钟，请勿断电或拔卡。", k_font(16), K_INK2, 18, 80);
        k_button(pages[3], 18, 165, 300, "开始迁移到另一存储", migrate, NULL);
        migration = k_label(pages[3], "", k_font(13), K_DIM, 18, 215);
        lv_obj_set_width(migration, 676);
        timer = lv_timer_create(refresh, 2000, NULL);
        (void)timer;
    }
    refresh(NULL);
    k_nav(pages[0]);
}
