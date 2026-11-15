/* 工具 menu + 系统信息 + 任务管理器.
 *
 * 工具 is a second-level list in the same style as 设置: borderless rows with a
 * hairline separator.  Both data pages are fed by device scripts that write
 * "#section"/"key|value" (sysinfo.sh) or "pid|name|cpu|rss|kill" (tasks.sh)
 * lines plus a "#end" sentinel; the scripts take ~0.4 s, so they are started
 * with fork+execl and picked up by a polling timer instead of blocking the UI.
 */
#include "ui.h"
#include "logic.h"
#include "ui_font.h"
#include "kit/kit.h"
#include "lvgl_port.h"
#include <dirent.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SCR_W    712
#define SCR_H    400
#define MARGIN   18
#define TOP_H    70
#define ROW_H    46
#define SEC_H    38
#define TASK_H   30
#define LABEL_W  140
#define VALUE_X  (MARGIN + LABEL_W)

#define SYS_OUT   "/tmp/sysinfo.out"
#define TASK_OUT  "/tmp/tasks.out"
#define SC        "/mnt/media_rw/emulated/StoryCam"

/* same OLED palette as the home screen */
#define C_BG     0x000000
#define C_TEXT   0xF2F0EC
#define C_DIM    0x8C8880
#define C_ACCENT K_ACCENT
#define C_LINE   0x232019

static lv_obj_t *scr_tools, *scr_sys, *scr_tasks;
static lv_obj_t *sys_list, *task_list, *task_info;
static int loading_sys, loading_tasks;
static lv_timer_t *tick;

static void load_sys(void);
static void load_tasks(void);
static void back_to_tools(void);
static void back_home_cb(lv_event_t *e);
static void back_to_tools_cb(lv_event_t *e);

/* 调频器名字内核里是英文标识符，界面上一律显示中文（原始名只用于写 sysfs） */
static const char *gov_cn(const char *raw)
{
    if (!raw) return "";
    if (!strcmp(raw, "walt"))         return "低功耗";
    if (!strcmp(raw, "conservative")) return "保守";
    if (!strcmp(raw, "powersave"))    return "省电";
    if (!strcmp(raw, "performance"))  return "性能";
    if (!strcmp(raw, "schedutil"))    return "调度";
    if (!strcmp(raw, "ondemand"))     return "按需";
    if (!strcmp(raw, "interactive"))  return "交互";
    if (!strcmp(raw, "userspace"))    return "手动";
    return "其它";
}

/* ------------------------------ builders ------------------------------ */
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

static lv_obj_t *mk_pill(lv_obj_t *p, int x, int y, int w, const char *txt,
                         lv_event_cb_t cb)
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
    lv_obj_set_style_text_font(l, ui_font(18), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(0xCFCBC4), 0);
    lv_obj_center(l);
    return b;
}

/* 所有工具页的 header 都走 kit：返回键是文字式、只有一条横贯细线，
 * 跟首页/设置保持同一套语言（不再各自画一个带边框的按钮） */
static lv_obj_t *mk_screen(lv_obj_t **scr, const char *title, lv_event_cb_t back_cb,
                           const char *right_txt, lv_event_cb_t right_cb)
{
    lv_obj_t *act = NULL;
    *scr = k_screen(title, back_cb, right_txt, right_cb, &act);
    return act;
}

static lv_obj_t *mk_scroll(lv_obj_t *scr)
{
    lv_obj_t *l = lv_obj_create(scr);
    lv_obj_set_pos(l, MARGIN, TOP_H);
    lv_obj_set_size(l, SCR_W - MARGIN * 2, SCR_H - TOP_H - 8);
    lv_obj_set_style_bg_opa(l, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(l, 0, 0);
    lv_obj_set_style_radius(l, 0, 0);
    lv_obj_set_style_pad_all(l, 0, 0);
    lv_obj_set_scroll_dir(l, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(l, LV_SCROLLBAR_MODE_AUTO);
    return l;
}

/* ------------------------------ async load ------------------------------ */
static void run_script(const char *script, const char *out)
{
    remove(out);
    pid_t pid = fork();
    if (pid == 0) {
        if (!freopen(out, "w", stdout)) _exit(126);
        execl("/bin/sh", "sh", script, (char *)NULL);
        _exit(127);
    }
}

static int file_ready(const char *out)
{
    FILE *f = fopen(out, "r");
    if (!f) return 0;
    char line[256];
    int ready = 0;
    while (fgets(line, sizeof line, f)) {
        if (!strncmp(line, "#end", 4)) { ready = 1; break; }
    }
    fclose(f);
    return ready;
}

/* ------------------------------ 系统信息 ------------------------------ */
static void build_sys(void)
{
    lv_obj_clean(sys_list);
    FILE *f = fopen(SYS_OUT, "r");
    if (!f) { mk_label(sys_list, "读取失败", 18, 0xFF3B30, 8, 8); return; }
    int y = 2;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!line[0]) continue;
        if (line[0] == '#') {
            if (!strncmp(line, "#end", 4)) break;
            mk_label(sys_list, line + 1, 15, C_ACCENT, 6, y + 10);
            mk_box(sys_list, 6, y + 32, SCR_W - MARGIN * 2 - 12, 1, 0xF2F0EC, (lv_opa_t)C_LINE, 0);
            y += SEC_H;
            continue;
        }
        char *bar = strchr(line, '|');
        if (!bar) continue;
        *bar = 0;
        mk_label(sys_list, line, 15, C_DIM, 6, y + 6);
        lv_obj_t *v = mk_label(sys_list, bar + 1, 15, C_TEXT, VALUE_X, y + 6);
        lv_obj_set_width(v, SCR_W - MARGIN - VALUE_X - 6);
        lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
        y += ROW_H;
    }
    fclose(f);
}

static void load_sys(void)
{
    lv_obj_clean(sys_list);
    mk_label(sys_list, "读取中…", 18, C_DIM, 8, 8);
    run_script(SC "/sysinfo.sh", SYS_OUT);
    loading_sys = 1;
}

/* ----------------------------- 任务管理器 ----------------------------- */
#define MAX_TASKS 40
struct task { int pid; char name[32]; float cpu; int rss_kb; int killable; };
static struct task tasks[MAX_TASKS];
static int ntask;
static int kill_pid;
static char kill_name[40];
static lv_obj_t *modal;

static void modal_close(void)
{
    if (modal) { lv_obj_del_async(modal); modal = NULL; }
}

static void modal_cancel_cb(lv_event_t *e) { (void)e; modal_close(); }

static void (*confirm_cb)(void);

static void modal_ok_cb(lv_event_t *e)
{
    (void)e;
    modal_close();
    if (confirm_cb) confirm_cb();
}

/* generic confirm dialog: the OK button runs cb */
static void ask_confirm(const char *title, const char *sub, const char *note,
                        const char *ok, void (*cb)(void))
{
    confirm_cb = cb;

    modal = mk_box(lv_layer_top(), 0, 0, SCR_W, SCR_H, 0x000000, LV_OPA_60, 0);
    lv_obj_add_flag(modal, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(modal, modal_cancel_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *panel = mk_box(modal, 0, 0, 460, 190, 0x14120F, LV_OPA_COVER, 0);
    lv_obj_center(panel);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_border_width(panel, 1, 0);
    lv_obj_set_style_border_color(panel, lv_color_hex(0xF2F0EC), 0);
    lv_obj_set_style_border_opa(panel, (lv_opa_t)26, 0);

    mk_label(panel, title, 22, C_TEXT, 24, 22);
    lv_obj_t *n = mk_label(panel, sub, 17, C_DIM, 24, 60);
    lv_obj_set_width(n, 412);
    lv_label_set_long_mode(n, LV_LABEL_LONG_DOT);
    mk_label(panel, note, 14, 0x6B655C, 24, 90);

    mk_pill(panel, 24, 128, 180, "取消", modal_cancel_cb);
    lv_obj_t *k = mk_pill(panel, 256, 128, 180, ok, modal_ok_cb);
    lv_obj_set_style_border_color(k, lv_color_hex(0xFF3B30), 0);
    lv_obj_set_style_border_opa(k, (lv_opa_t)120, 0);
}

static int kill_pid;
static char kill_name[40];

static void do_kill(void)
{
    if (kill_pid > 1) {
        if (kill(kill_pid, SIGTERM) == 0) ui_toast("已结束进程");
        else                              ui_toast("结束失败");
    }
    loading_tasks = 0;              /* let the refresh start again */
    load_tasks();
}

static void ask_kill(int pid, const char *name)
{
    kill_pid = pid;
    snprintf(kill_name, sizeof kill_name, "%s", name);
    char sub[80];
    snprintf(sub, sizeof sub, "%s (pid %d)", name, pid);
    ask_confirm("结束进程？", sub, "SIGTERM · 系统进程不可结束", "结束", do_kill);
}

static void task_row_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= ntask) return;
    if (!tasks[i].killable) { ui_toast("系统进程，不可结束"); return; }
    ask_kill(tasks[i].pid, tasks[i].name);
}

static void build_tasks(void)
{
    lv_obj_clean(task_list);
    ntask = 0;
    FILE *f = fopen(TASK_OUT, "r");
    if (!f) { mk_label(task_list, "读取失败", 18, 0xFF3B30, 8, 8); return; }

    int y = 0;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!line[0]) continue;
        if (!strncmp(line, "#info|", 6)) { set_text(task_info, line + 6); continue; }
        if (!strncmp(line, "#end", 4)) break;
        if (ntask >= MAX_TASKS) continue;

        char *p1 = strchr(line, '|');
        char *p2 = p1 ? strchr(p1 + 1, '|') : NULL;
        char *p3 = p2 ? strchr(p2 + 1, '|') : NULL;
        char *p4 = p3 ? strchr(p3 + 1, '|') : NULL;
        if (!p1 || !p2 || !p3 || !p4) continue;
        *p1 = *p2 = *p3 = *p4 = 0;
        struct task *t = &tasks[ntask];
        t->pid = atoi(line);
        snprintf(t->name, sizeof t->name, "%s", p1 + 1);
        t->cpu = (float)atof(p2 + 1);
        t->rss_kb = atoi(p3 + 1);
        t->killable = atoi(p4 + 1);

        lv_obj_t *row = mk_box(task_list, 0, y, SCR_W - MARGIN * 2 - 6, TASK_H,
                               C_BG, LV_OPA_TRANSP, 0);
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(row, task_row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)ntask);
        lv_obj_set_style_bg_color(row, lv_color_hex(0xF2F0EC), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(row, (lv_opa_t)14, LV_STATE_PRESSED);
        lv_obj_set_style_radius(row, 0, LV_STATE_PRESSED);

        lv_obj_t *nm = mk_label(row, t->name, 15, t->killable ? C_TEXT : 0x6B655C, 6, 5);
        lv_obj_set_width(nm, 300);
        lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);

        char b[32];
        snprintf(b, sizeof b, "%d", t->pid);
        lv_obj_t *pid = mk_label(row, b, 14, C_DIM, 310, 6);
        lv_obj_set_width(pid, 70);
        lv_obj_set_style_text_align(pid, LV_TEXT_ALIGN_RIGHT, 0);

        snprintf(b, sizeof b, "%.1f%%", t->cpu);
        lv_obj_t *cpu = mk_label(row, b, 14, t->cpu > 1.0f ? 0x3DDC84 : C_DIM, 386, 6);
        lv_obj_set_width(cpu, 80);
        lv_obj_set_style_text_align(cpu, LV_TEXT_ALIGN_RIGHT, 0);

        snprintf(b, sizeof b, "%.1fM", t->rss_kb / 1024.0f);
        lv_obj_t *mem = mk_label(row, b, 14, C_DIM, 472, 6);
        lv_obj_set_width(mem, 90);
        lv_obj_set_style_text_align(mem, LV_TEXT_ALIGN_RIGHT, 0);

        mk_box(task_list, 6, y + TASK_H - 1, SCR_W - MARGIN * 2 - 18, 1,
               0xF2F0EC, (lv_opa_t)C_LINE, 0);
        y += TASK_H;
        ntask++;
    }
    fclose(f);
    if (ntask == 0) mk_label(task_list, "没有进程数据", 18, C_DIM, 8, 8);
}

static void load_tasks(void)
{
    if (loading_tasks) return;
    lv_obj_clean(task_list);
    mk_label(task_list, "读取中…", 18, C_DIM, 8, 8);
    run_script(SC "/tasks.sh", TASK_OUT);
    loading_tasks = 1;
}

static void refresh_sys_cb(lv_event_t *e)   { (void)e; loading_sys = 0;   load_sys(); }
static void refresh_tasks_cb(lv_event_t *e) { (void)e; loading_tasks = 0; load_tasks(); }

/* ------------------------------ sysfs helpers ------------------------------ */
static void rd_str(const char *dir, const char *file, char *out, size_t n)
{
    char p[192];
    snprintf(p, sizeof p, "%s/%s", dir, file);
    out[0] = 0;
    FILE *f = fopen(p, "r");
    if (!f) return;
    if (!fgets(out, (int)n, f)) out[0] = 0;
    fclose(f);
    out[strcspn(out, "\r\n")] = 0;
}

static int rd_int(const char *dir, const char *file)
{
    char b[32];
    rd_str(dir, file, b, sizeof b);
    return atoi(b);
}

/* ------------------------------- CPU 调频 -------------------------------
 * Three qcom-cpufreq-hw policies (0-2 little, 3-6 mid, 7 prime).  Reading the
 * cluster state is a handful of sysfs reads, so it is done live in C — no
 * script round-trip — and the governor is applied by writing the file. */
#define NCLUST 3
struct cluster {
    const char *dir, *label;
    int first_cpu;          /* to check cpu<N>/online */
    char gov[24];
    int cur, mn, mx, online;
    lv_obj_t *lbl_gov, *lbl_freq;
};
static struct cluster CL[NCLUST] = {
    { "/sys/devices/system/cpu/cpufreq/policy0", "小核 0-2", 0, {0}, 0, 0, 0, 1, NULL, NULL },
    { "/sys/devices/system/cpu/cpufreq/policy3", "中核 3-6", 3, {0}, 0, 0, 0, 1, NULL, NULL },
    { "/sys/devices/system/cpu/cpufreq/policy7", "大核 7",   7, {0}, 0, 0, 0, 1, NULL, NULL },
};
#define NGOV 6
static lv_obj_t *gov_btn[NGOV];
static char gov_name[NGOV][20];
static int ngov;
static lv_obj_t *scr_cpu, *scr_temp;

/* ------------------- per-core on/off switches (cpu0..cpu7) -------------------
 * cpu0 has no online file (it can never be offlined), the rest are writable.
 * core_ctl may hot-unplug a core again when it is idle, so the chips always
 * show the state read back from the kernel, not what was requested. */
#define NCORE 8
static lv_obj_t *core_chip[NCORE];
static lv_obj_t *core_lbl[NCORE];

static int  rd_int_path(const char *path);      /* defined with cpu_read() below */
static void cpu_read(void);

static void core_path(int cpu, char *out, size_t n)
{
    snprintf(out, n, "/sys/devices/system/cpu/cpu%d/online", cpu);
}

static int core_state(int cpu)      /* 1 online, 0 offline, -1 no online file */
{
    char p[96];
    core_path(cpu, p, sizeof p);
    return rd_int_path(p);
}

static void core_paint(int i)
{
    if (!core_chip[i]) return;
    int s = core_state(i);
    int on = (s < 0) ? 1 : s;       /* cpu0 is always online */
    lv_obj_set_style_bg_color(core_chip[i], lv_color_hex(on ? 0x1F1B15 : 0x18160F), 0);
    lv_obj_set_style_border_color(core_chip[i], lv_color_hex(K_LINE), 0);
    lv_obj_set_style_border_opa(core_chip[i], (lv_opa_t)(on ? 140 : C_LINE), 0);
    if (core_lbl[i])
        lv_obj_set_style_text_color(core_lbl[i], lv_color_hex(on ? K_INK : K_FAINT), 0);
}

static void core_btn_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    int s = core_state(i);
    if (s < 0) { ui_toast("核心 0 不能关闭"); return; }
    char p[96];
    core_path(i, p, sizeof p);
    FILE *f = fopen(p, "w");
    if (!f) { ui_toast("该核心不支持开关"); return; }
    fputs(s ? "0" : "1", f);
    fclose(f);
    char b[64];
    snprintf(b, sizeof b, "核心 %d 已%s", i, s ? "关闭" : "开启");
    ui_toast(b);
    cpu_read();                     /* cluster rows + chips follow the kernel */
    for (int k = 0; k < NCORE; k++) core_paint(k);
}

static int rd_int_path(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    int v = -1;
    if (fscanf(f, "%d", &v) != 1) v = -1;
    fclose(f);
    return v;
}

/* core_ctl hot-unplugs the prime cluster when it is idle.  An offline core
 * keeps reporting its last scaling_cur_freq (which is how "the big core is
 * stuck at 864 MHz" happens), so report the real state instead. */
static int cpu_is_online(int cpu)
{
    char p[96];
    snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/online", cpu);
    int v = rd_int_path(p);
    return v < 0 ? 1 : v;      /* cpu0 has no online file: always on */
}

static void cpu_read(void)
{
    for (int i = 0; i < NCLUST; i++) {
        struct cluster *c = &CL[i];
        rd_str(c->dir, "scaling_governor", c->gov, sizeof c->gov);
        c->cur = rd_int(c->dir, "scaling_cur_freq");
        c->mn  = rd_int(c->dir, "scaling_min_freq");
        c->mx  = rd_int(c->dir, "scaling_max_freq");
        c->online = cpu_is_online(c->first_cpu);
        if (c->lbl_gov) {
            char b[96];
            if (c->online)
                snprintf(b, sizeof b, "%s · %d–%d MHz", gov_cn(c->gov), c->mn / 1000, c->mx / 1000);
            else
                snprintf(b, sizeof b, "核心已关闭 · 空闲省电");
            set_text(c->lbl_gov, b);
        }
        if (c->lbl_freq) {
            char b[32];
            if (c->online) snprintf(b, sizeof b, "%d MHz", c->cur / 1000);
            else           snprintf(b, sizeof b, "离线");
            set_text(c->lbl_freq, b);
        }
    }
    for (int i = 0; i < ngov; i++) {
        int on = (strcmp(gov_name[i], CL[0].gov) == 0);
        lv_obj_set_style_border_color(gov_btn[i], lv_color_hex(on ? C_ACCENT : K_LINE), 0);
        lv_obj_set_style_border_opa(gov_btn[i], (lv_opa_t)(on ? 200 : C_LINE), 0);
    }
    for (int i = 0; i < NCORE; i++) core_paint(i);
}

static void gov_apply(const char *gov)
{
    for (int i = 0; i < NCLUST; i++) {
        char p[176];
        snprintf(p, sizeof p, "%s/scaling_governor", CL[i].dir);
        FILE *f = fopen(p, "w");
        if (!f) continue;
        fputs(gov, f);
        fclose(f);
    }
    cpu_read();
    ui_toast("调频器已切换");
}

static void gov_btn_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i >= 0 && i < ngov) gov_apply(gov_name[i]);
}

static void build_cpu(void)
{
    mk_screen(&scr_cpu, "CPU 调频", back_to_tools_cb, NULL, NULL);

    int y = 70;
    for (int i = 0; i < NCLUST; i++) {
        struct cluster *c = &CL[i];
        mk_label(scr_cpu, c->label, 20, C_TEXT, MARGIN + 6, y);
        c->lbl_freq = mk_label(scr_cpu, "--", 20, C_TEXT, MARGIN + 140, y);
        lv_obj_set_width(c->lbl_freq, 170);
        lv_obj_set_style_text_align(c->lbl_freq, LV_TEXT_ALIGN_RIGHT, 0);
        c->lbl_gov = mk_label(scr_cpu, "--", 15, C_DIM, MARGIN + 330, y + 4);
        mk_box(scr_cpu, MARGIN, y + 34, SCR_W - MARGIN * 2, 1, 0xF2F0EC, (lv_opa_t)C_LINE, 0);
        y += 44;
    }

    mk_label(scr_cpu, "调频器（三簇同时切换）", 16, C_DIM, MARGIN + 6, y + 6);
    y += 36;

    char avail[128];
    rd_str(CL[0].dir, "scaling_available_governors", avail, sizeof avail);
    char *p = avail;
    while (*p && ngov < NGOV) {
        while (*p == ' ') p++;
        if (!*p) break;
        char *sp = strchr(p, ' ');
        size_t len = sp ? (size_t)(sp - p) : strlen(p);
        if (len >= sizeof gov_name[0]) len = sizeof gov_name[0] - 1;
        memcpy(gov_name[ngov], p, len);
        gov_name[ngov][len] = 0;
        ngov++;
        if (!sp) break;
        p = sp + 1;
    }

    int bx = MARGIN, by = y;
    for (int i = 0; i < ngov; i++) {
        const int w = 128, gap = 6;
        if (bx + w > SCR_W - MARGIN) { bx = MARGIN; by += 50; }
        gov_btn[i] = mk_pill(scr_cpu, bx, by, w, gov_cn(gov_name[i]), NULL);
        lv_obj_add_event_cb(gov_btn[i], gov_btn_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        bx += w + gap;
    }

    /* per-core switches: 8 chips along the bottom */
    mk_label(scr_cpu, "核心开关（0-7 · 灰=已关闭）", 14, C_DIM, MARGIN + 6, 330);
    {
        const int cw = 78, cgap = 4;
        int cx = MARGIN;
        for (int i = 0; i < NCORE; i++) {
            core_chip[i] = mk_box(scr_cpu, cx, 352, cw, 38, 0x18160F, LV_OPA_COVER, 0);
            lv_obj_set_style_border_width(core_chip[i], 1, 0);
            lv_obj_set_style_border_color(core_chip[i], lv_color_hex(0xF2F0EC), 0);
            lv_obj_set_style_border_opa(core_chip[i], (lv_opa_t)C_LINE, 0);
            lv_obj_add_flag(core_chip[i], LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(core_chip[i], core_btn_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
            char b[8];
            snprintf(b, sizeof b, "%d", i);
            core_lbl[i] = mk_label(core_chip[i], b, 18, 0x6B655C, 0, 0);
            lv_obj_center(core_lbl[i]);
            cx += cw + cgap;
        }
        for (int i = 0; i < NCORE; i++) core_paint(i);
    }
    cpu_read();
}

/* ------------------------------- 温度监控 ------------------------------- */
#define MAXZONE 20
struct zone { char name[24]; int mc; lv_obj_t *row, *lbl_t, *lbl_v; };
static struct zone Z[MAXZONE];
static lv_obj_t *temp_sum;
static lv_obj_t *temp_list;

static int zone_cmp(const void *a, const void *b)
{
    const struct zone *x = a, *y = b;
    return y->mc - x->mc;                     /* hottest first */
}

static void temp_read(void)
{
    static struct zone all[128];
    int n = 0;
    DIR *d = opendir("/sys/class/thermal");
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && n < 128) {
        if (strncmp(e->d_name, "thermal_zone", 12) != 0) continue;
        char dir[96], nm[24];
        snprintf(dir, sizeof dir, "/sys/class/thermal/%s", e->d_name);
        rd_str(dir, "type", nm, sizeof nm);
        int mc = rd_int(dir, "temp");
        if (!nm[0] || mc <= -20000 || mc >= 200000) continue;   /* invalid/absent */
        snprintf(all[n].name, sizeof all[n].name, "%s", nm);
        all[n].mc = mc;
        n++;
    }
    closedir(d);
    if (n == 0) return;
    qsort(all, n, sizeof all[0], zone_cmp);

    char b[64];
    snprintf(b, sizeof b, "最高 %.1f°C · %s · 共 %d 个热区", all[0].mc / 1000.0, all[0].name, n);
    set_text(temp_sum, b);

    int lim = n < MAXZONE ? n : MAXZONE;
    for (int i = 0; i < MAXZONE; i++) {
        if (i < lim) {
            snprintf(b, sizeof b, "%.1f°C", all[i].mc / 1000.0);
            set_text(Z[i].lbl_t, all[i].name);
            set_text(Z[i].lbl_v, b);
            uint32_t col = all[i].mc >= 70000 ? 0xFF3B30
                         : all[i].mc >= 55000 ? 0xFFD400 : 0x3DDC84;
            lv_obj_set_style_text_color(Z[i].lbl_v, lv_color_hex(col), 0);
            lv_obj_clear_flag(Z[i].row, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(Z[i].row, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void build_temp(void)
{
    mk_screen(&scr_temp, "温度监控", back_to_tools_cb, NULL, NULL);
    temp_sum = mk_label(scr_temp, "…", 16, C_DIM, MARGIN + 6, 60);

    temp_list = mk_scroll(scr_temp);
    lv_obj_set_pos(temp_list, MARGIN, 86);
    lv_obj_set_height(temp_list, SCR_H - 86 - 8);

    for (int i = 0; i < MAXZONE; i++) {
        lv_obj_t *r = mk_box(temp_list, 0, i * 26, SCR_W - MARGIN * 2 - 6, 26,
                             C_BG, LV_OPA_TRANSP, 0);
        Z[i].row = r;
        Z[i].lbl_t = mk_label(r, "", 16, C_TEXT, 6, 3);
        Z[i].lbl_v = mk_label(r, "", 16, C_DIM, SCR_W - MARGIN * 2 - 100, 3);
        lv_obj_set_width(Z[i].lbl_v, 94);
        lv_obj_set_style_text_align(Z[i].lbl_v, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_add_flag(r, LV_OBJ_FLAG_HIDDEN);
    }
}

/* ------------------------------- 充电 -------------------------------
 * Live sysfs reads (no script): battery + USB input, power computed here. */
#define CHG_ROWS 13
static lv_obj_t *scr_chg;
static lv_obj_t *chg_val[CHG_ROWS];
static const char *const CHG_LABEL[CHG_ROWS] = {
    "状态", "电量", "输入电压", "输入电流", "输入功率", "输入上限",
    "电池电压", "电池电流", "电池功率", "电池温度", "USB 温度", "健康", "满电容量"
};

static void chg_read(void)
{
    struct power p;
    logic_power_read(&p);
    char b[48];
    int i = 0;

    const char *st = p.full ? "已充满" : p.charging ? "充电中" : p.online ? "已接入" : "未充电";
    set_text(chg_val[i], st);
    lv_obj_set_style_text_color(chg_val[i], lv_color_hex(
        p.full ? 0xFFD400 : p.charging ? 0x34d399 : C_DIM), 0);
    i++;

    snprintf(b, sizeof b, "%d%%", p.capacity);                       set_text(chg_val[i++], b);
    snprintf(b, sizeof b, "%.2f V", p.in_uv / 1000000.0);            set_text(chg_val[i++], b);
    snprintf(b, sizeof b, "%d mA", p.in_ua / 1000);                  set_text(chg_val[i++], b);
    snprintf(b, sizeof b, "%.2f W", p.in_uv / 1000000.0 * p.in_ua / 1000000.0); set_text(chg_val[i++], b);
    snprintf(b, sizeof b, "%d mA", p.in_ua_max / 1000);              set_text(chg_val[i++], b);
    snprintf(b, sizeof b, "%.2f V", p.batt_uv / 1000000.0);          set_text(chg_val[i++], b);
    snprintf(b, sizeof b, "%d mA", p.batt_ua / 1000);                set_text(chg_val[i++], b);
    snprintf(b, sizeof b, "%.2f W", p.batt_uv / 1000000.0 * p.batt_ua / 1000000.0); set_text(chg_val[i++], b);
    snprintf(b, sizeof b, "%.1f°C", p.batt_temp / 10.0);             set_text(chg_val[i++], b);
    snprintf(b, sizeof b, "%.1f°C", p.usb_temp / 10.0);              set_text(chg_val[i++], b);
    set_text(chg_val[i++], p.health[0] ? p.health : "--");
    snprintf(b, sizeof b, "%d mAh", p.charge_full / 1000);           set_text(chg_val[i++], b);
}

static void build_chg(void)
{
    mk_screen(&scr_chg, "充电", back_to_tools_cb, NULL, NULL);
    lv_obj_t *l = mk_scroll(scr_chg);
    for (int i = 0; i < CHG_ROWS; i++) {
        int y = i * 26;
        lv_obj_t *r = mk_box(l, 0, y, SCR_W - MARGIN * 2 - 6, 26, C_BG, LV_OPA_TRANSP, 0);
        mk_label(r, CHG_LABEL[i], 16, C_DIM, 6, 3);
        chg_val[i] = mk_label(r, "--", 16, C_TEXT, SCR_W - MARGIN * 2 - 130, 3);
        lv_obj_set_width(chg_val[i], 124);
        lv_obj_set_style_text_align(chg_val[i], LV_TEXT_ALIGN_RIGHT, 0);
    }
}

/* ------------------------------ 工具 menu ------------------------------ */
struct toolrow { const char *title, *sub; int id; };
#define NTOOLS 14
static const struct toolrow TOOLS[NTOOLS] = {
    { "远程桌面",   "连接到电脑桌面",        8 },
    { "系统信息",   "系统 · 硬件 · 身份",    0 },
    { "任务管理器", "进程 · 处理器 · 内存",     1 },
    { "CPU 调频",   "三簇频率 · 调频器",     2 },
    { "温度监控",   "热区实时温度",          3 },
    { "充电",       "电压 · 电流 · 功率",    4 },
    { "屏幕与背光", "主屏 / 副屏 · 息屏",    9 },
    { "长续航模式", "降亮度 · 关副屏 · 省电", 10 },
    { "无线热点",   "手机直连 · 传输文件",   11 },
    { "剪贴板历史", "取用 / 清空",           12 },
    { "屏幕截图",   "存到 /tmp/screen.bmp", 5 },
    { "重启桌面",   "重启 desktop-ui 服务",  6 },
    { "关机",       "关闭设备电源",          7 },
    { "重启至 Android", "一次性启动 Android 12 · 失败回原系统", 13 },
};

static void do_restart(void)
{
    /* outlive ourselves: systemd brings the unit back after we die */
    if (system("setsid sh -c 'sleep 1; systemctl restart desktop-ui' >/dev/null 2>&1 &") < 0) { /* ignore */ }
    ui_toast("正在重启桌面…");
}

static void do_android(void)
{
    if (access("/data/Action5Android/boot-control.py", R_OK) != 0) {
        ui_toast("Android 启动入口未安装"); return;
    }
    if (access("/run/storycam-debian/running", F_OK) == 0) {
        ui_toast("请先退出 Debian"); return;
    }
    if (system("systemd-run --unit=action5-android-start --collect /bin/sh /mnt/media_rw/emulated/Action5Android/boot-once.sh >/tmp/android-request.log 2>&1") != 0)
        ui_toast("启动失败，请检查 /tmp/android-request.log");
    else ui_toast("正在切换到 Android…");
}

static void do_poweroff(void)
{
    /* restore stock first so the next boot is clean, then cut power */
    if (system("setsid sh -c 'sleep 2; systemctl poweroff' >/dev/null 2>&1 &") < 0) { /* ignore */ }
    ui_toast("正在关机…");
}

static void tool_row_cb(lv_event_t *e)
{
    int id = (int)(intptr_t)lv_event_get_user_data(e);
    switch (id) {
    case 0: ui_show_sysinfo(); break;
    case 1: ui_show_tasks();   break;
    case 2: ui_show_cpu();     break;
    case 3: ui_show_temp();    break;
    case 4: ui_show_charge();  break;
    case 5:
        if (lvgl_port_snapshot("/tmp/screen.bmp") == 0) ui_toast("已存 /tmp/screen.bmp");
        else                                            ui_toast("截图失败");
        break;
    case 6:
        ask_confirm("重启桌面？", "desktop-ui 服务会重启", "界面会短暂消失后自行恢复", "重启", do_restart);
        break;
    case 7:
        ask_confirm("关闭设备？", "会立即切断电源", "再次开机需要按机身电源键", "关机", do_poweroff);
        break;
    case 8: ui_show_rdp();     break;
    case 9:  ui_show_disp();     break;
    case 10: ui_show_longlife(); break;
    case 11: ui_show_hotspot();  break;
    case 12: ui_show_clip();     break;
    case 13:
        ask_confirm("重启至 Android？", "会退出当前界面并重启相机", "仅本次进入 Android；失败回原系统", "重启", do_android);
        break;
    default:
        break;
    }
}

/* 分组：一屏可点项 <=5 是小屏的硬预算，13 项必须切开 */
static const int GRP_SYS[]  = { 0, 1, 2, 3, 4 };
static const int GRP_DISP[] = { 9, 10, 11, 13 };
static const int GRP_MISC[] = { 12, 8, 5, 6, 7 };

static const struct toolrow *by_id(int id)
{
    for (int i = 0; i < NTOOLS; i++)
        if (TOOLS[i].id == id) return &TOOLS[i];
    return &TOOLS[0];
}

static void build_tools(void)
{
    mk_screen(&scr_tools, "工具", back_home_cb, NULL, NULL);
    const int w = SCR_W - K_PAD * 2;
    lv_obj_t *l = k_pane(scr_tools, K_PAD, K_HEAD_H + 12, w, SCR_H - K_HEAD_H - 20, 1);

    struct { const char *name; const int *ids; int n; } sec[] = {
        { "系统",           GRP_SYS,  (int)(sizeof GRP_SYS  / sizeof GRP_SYS[0])  },
        { "屏幕与电源",      GRP_DISP, (int)(sizeof GRP_DISP / sizeof GRP_DISP[0]) },
        { "其它",           GRP_MISC, (int)(sizeof GRP_MISC / sizeof GRP_MISC[0]) },
    };
    int y = 2;
    for (int s = 0; s < 3; s++) {
        k_group(l, 0, y, sec[s].name);
        y += 30;
        for (int i = 0; i < sec[s].n; i++) {
            const struct toolrow *r = by_id(sec[s].ids[i]);
            k_list_row(l, y, w, r->title, NULL, tool_row_cb, (void *)(intptr_t)r->id);
            y += K_ROW_H;
        }
        y += 14;
    }
}

/* ------------------------------- timer ------------------------------- */
static void tick_cb(lv_timer_t *t)
{
    static int n;
    (void)t;
    /* Nothing to do unless one of the tool screens is up: pausing here is what
     * keeps the idle loop from waking five times a second for no reason. */
    lv_obj_t *act = lv_scr_act();
    int live = (act == scr_cpu) || (act == scr_temp) || (act == scr_chg);
    int loading = loading_sys || loading_tasks;
    if (!live && !loading)
        return;

    if (loading_sys && file_ready(SYS_OUT))    { loading_sys = 0;   build_sys(); }
    if (loading_tasks && file_ready(TASK_OUT)) { loading_tasks = 0; build_tasks(); }
    if (!live)
        return;

    if (++n < 5) return;
    n = 0;
    if (act == scr_cpu)       cpu_read();
    else if (act == scr_temp) temp_read();
    else if (act == scr_chg)  chg_read();
}

/* --------------------------------- API --------------------------------- */
void ui_tools_init(void)
{
    build_tools();

    /* 系统信息 */
    lv_obj_t *rs = mk_screen(&scr_sys, "系统信息", back_to_tools_cb, "刷新", NULL);
    lv_obj_add_event_cb(rs, refresh_sys_cb, LV_EVENT_CLICKED, NULL);
    sys_list = mk_scroll(scr_sys);

    /* 任务管理器 */
    lv_obj_t *rt = mk_screen(&scr_tasks, "任务管理器", back_to_tools_cb, "刷新", NULL);
    lv_obj_add_event_cb(rt, refresh_tasks_cb, LV_EVENT_CLICKED, NULL);
    task_info = mk_label(scr_tasks, "…", 15, C_DIM, MARGIN, 58);

    /* column titles live on the screen: the list is rebuilt on every refresh */
    lv_obj_t *h1 = mk_label(scr_tasks, "名称", 14, 0x6B655C, MARGIN + 6, 80);
    lv_obj_t *h2 = mk_label(scr_tasks, "进程号", 14, 0x6B655C, MARGIN + 310, 80);
    lv_obj_set_width(h2, 70);
    lv_obj_set_style_text_align(h2, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_t *h3 = mk_label(scr_tasks, "CPU", 14, 0x6B655C, MARGIN + 386, 80);
    lv_obj_set_width(h3, 80);
    lv_obj_set_style_text_align(h3, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_t *h4 = mk_label(scr_tasks, "内存", 14, 0x6B655C, MARGIN + 472, 80);
    lv_obj_set_width(h4, 90);
    lv_obj_set_style_text_align(h4, LV_TEXT_ALIGN_RIGHT, 0);
    (void)h1;

    task_list = mk_scroll(scr_tasks);
    lv_obj_set_pos(task_list, MARGIN, 98);
    lv_obj_set_height(task_list, SCR_H - 98 - 8);

    /* 实时页面 */
    build_cpu();
    build_temp();
    build_chg();

    tick = lv_timer_create(tick_cb, 200, NULL);
}

void ui_show_tools(void)
{
    k_nav(scr_tools);
}

static void back_to_tools(void)
{
    k_rev();
    k_nav(scr_tools);
}

static void back_home_cb(lv_event_t *e)      { (void)e; k_rev(); ui_show_home(); }
static void back_to_tools_cb(lv_event_t *e)  { (void)e; back_to_tools(); }

void ui_show_sysinfo(void)
{
    load_sys();
    k_nav(scr_sys);
}

void ui_show_tasks(void)
{
    load_tasks();
    k_nav(scr_tasks);
}

void ui_show_cpu(void)
{
    cpu_read();
    k_nav(scr_cpu);
}

void ui_show_temp(void)
{
    temp_read();
    k_nav(scr_temp);
}

void ui_show_charge(void)
{
    chg_read();
    k_nav(scr_chg);
}
