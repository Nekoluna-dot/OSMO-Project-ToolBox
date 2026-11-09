/* Entry point: wires platform + UI design + logic. */
#include "lvgl.h"
#include "lvgl_port.h"
#include "ui/ui.h"
#include "ui/ui_font.h"
#include "ui/ui_debug.h"
#include "logic/logic.h"
#include <execinfo.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

/* Crash breadcrumb: keep the last fault's stack in the log so a field crash
 * is diagnosable without a debugger on the camera. */
static void on_crash(int sig)
{
    void *bt[40];
    int n = backtrace(bt, 40);
    fprintf(stderr, "lvgl: crash sig=%d frames=%d\n", sig, n);
    for (int i = 0; i < n; i++)
        fprintf(stderr, "  #%02d %p\n", i, bt[i]);
    fflush(stderr);
    _exit(128 + sig);
}

static void on_term(int s)
{
    (void)s;
    g_run = 0;
}

/* Debug hook (same idea as the RID receiver): SIGUSR1 dumps the current frame
 * to /tmp/screen.bmp.  SIGUSR2 walks forward through every screen, so all of
 * them can be inspected over adb without touching the panel:
 *     kill -USR2 $(pidof lvgl-ui)   # 下一屏
 *     kill -USR1 $(pidof lvgl-ui)   # 存一张 /tmp/screen.bmp
 */
static volatile sig_atomic_t g_snap;
static volatile sig_atomic_t g_page;

static void on_usr1(int s)
{
    (void)s;
    g_snap = 1;
}

static void on_usr2(int s)
{
    (void)s;
    g_page = 1;
}

int main(void)
{
    signal(SIGTERM, on_term);
    signal(SIGINT, on_term);
    signal(SIGUSR1, on_usr1);
    signal(SIGUSR2, on_usr2);
    signal(SIGSEGV, on_crash);
    signal(SIGABRT, on_crash);

    if (lvgl_port_init("lvgl-ui") != 0) {
        fprintf(stderr, "lvgl_port_init failed\n");
        return 1;
    }
    ui_font_init();        /* CJK font (FreeType) */
    logic_init();          /* app logic + device backends (WiFi / backlight) */
    ui_create();           /* home screen */
    ui_settings_init();    /* settings / WiFi / password screens */
    ui_external_display_init();
    ui_tools_init();       /* 工具 menu + 系统信息 + 任务管理器 */
    ui_gallery_init();     /* 相册 browser + player */
    ui_more_init();        /* 更多 (雷达 + AI) and the AI screens */
    ui_rdp_init();
             /* 远程桌面 (RDP) config + session screens */
    ui_ext_init();         /* 屏幕与背光 / 长续航 / 剪贴板 / 热点 */
    ui_debug_init();       /* 调试浮层（FPS / CPU），默认关 */

    while (g_run && lvgl_port_alive()) {
        /* lv_timer_handler() returns how long until LVGL next needs us, so the
         * loop can actually sleep instead of waking 200 times a second.  Cap it
         * at the input read period so touch latency stays imperceptible. */
        uint32_t next = lv_timer_handler();
        lvgl_port_poll();
        logic_poll();
        ui_ext_poll();     /* 息屏时把整屏画黑（AMOLED 背光 0 会被钳住） */
        if (g_snap) {
            g_snap = 0;
            if (lvgl_port_snapshot("/tmp/screen.bmp") == 0) {
                fprintf(stderr, "snapshot -> /tmp/screen.bmp\n");
                ui_debug_dump();
            }
        }
        if (g_page) {
            g_page = 0;
            /* 逐屏巡检：每收一次 SIGUSR2 换下一屏（截图验收用） */
            static int pg = -1;
            {   /* 调试直达：echo <序号> > /tmp/ui-page 再发 SIGUSR2，就跳到那一屏 */
                FILE *pf = fopen("/tmp/ui-page", "r");
                if (pf) {
                    int want = -1;
                    if (fscanf(pf, "%d", &want) == 1) pg = want - 1;
                    fclose(pf);
                    remove("/tmp/ui-page");
                }
            }
            static void (*const pages[])(void) = {
                ui_show_home, ui_show_settings, ui_show_tools, ui_show_sysinfo,
                ui_show_tasks, ui_show_cpu, ui_show_temp, ui_show_charge,
                ui_show_disp, ui_show_longlife, ui_show_hotspot,
                ui_show_clip, ui_show_gallery, ui_show_more, ui_show_ai, ui_show_rdp,
                ui_show_external_display,
            };
            int n = (int)(sizeof pages / sizeof pages[0]);
            pg = (pg + 1) % n;
            pages[pg]();
            fprintf(stderr, "debug: page %d/%d\n", pg, n - 1);
        }
        /* No input-latency penalty from a long sleep: lvgl_port_wait() wakes the
         * instant a touch arrives, and animation timers make `next` small. */
        if (next > 100) next = 100;
        if (next < 2)   next = 2;
        lvgl_port_wait(next);              /* sleeps, but wakes at once on input */
    }

    logic_restore();  /* restore stock weston + DJI if not already done */
    return 0;
}
