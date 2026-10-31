/* desktop_ui — Action 5 Pro 独立桌面（与相机功能脱离）
 *
 * 布局：顶栏（标题 + EXIT）+ 2x2 功能卡片。点击卡片给按压反馈，
 * 具体功能以后按卡加。目前只有"相机"卡有真实动作：退出桌面、
 * 恢复 DJI 原生服务（gui/sub_gui/dji_camera3）。
 *
 * 启动器负责停 DJI 服务；本程序退出时负责拉起（见 deploy/desktop-ui-run.sh）。
 */
#define _GNU_SOURCE
#include <wayland-client.h>
#include <cairo.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "xdg_shell_min.h"

#define WIDTH   712
#define HEIGHT  400
#define TOUCH   "fts_ts_3269"
#define GUI_SVC     "gui.service"
#define SUBGUI_SVC  "sub_gui.service"
#define CAM3_SVC    "dji_camera3.service"

/* ---------- 布局 ---------- */
#define HDR_H      64
#define MARGIN     20
#define GAP        16
#define COLS       3
#define CARD_W     ((WIDTH - MARGIN * 2 - (COLS - 1) * GAP) / COLS)
#define CARD_H     ((HEIGHT - HDR_H - MARGIN - GAP) / 2)
#define EXIT_W     120
#define EXIT_H     40

/* 浏览器键盘方式选择框 */
#define DLG_W      560
#define DLG_H      240
#define DLG_X      ((WIDTH - DLG_W) / 2)
#define DLG_Y      ((HEIGHT - DLG_H) / 2)
#define DLG_BTN_X  (DLG_X + 30)
#define DLG_BTN_W  (DLG_W - 60)
#define DLG_A_Y    (DLG_Y + 70)
#define DLG_B_Y    (DLG_Y + 146)
#define DLG_BTN_H  60

enum action { ACT_CAMERA, ACT_SETTINGS, ACT_BROWSER, ACT_GALLERY, ACT_TOOLS, N_ACT };

enum screen { SCR_HOME, SCR_SETTINGS, SCR_WIFI };
enum wstate { WS_IDLE, WS_SCANNING, WS_CONNECTING };

#define MAXNET 16
struct net { char ssid[64]; int dbm; char sec[8]; };

/* 软键盘：4 行字符区 + 1 行功能区（模式切换/空格/连接） */
static const char *KB_ABC[4][10] = {
    { "1","2","3","4","5","6","7","8","9","0" },
    { "q","w","e","r","t","y","u","i","o","p" },
    { "a","s","d","f","g","h","j","k","l","Del" },
    { "Shift","z","x","c","v","b","n","m",",","." },
};
static const char *KB_SYM[4][10] = {
    { "!","@","#","$","%","^","&","*","(",")" },
    { "-","_","=","+","[","]","{","}",":",";" },
    { "'","\"","\\","|",",",".","/","?","~","Del" },
    { "<",">","`","^","$","#","%","&","=","+" },
};
#define KB_ROWS  5
#define KB_X0    8
#define KB_W     66
#define KB_Y0    112
#define KB_H     52
#define KB_GAP   4

struct card {
    const char *label;
    const char *sub;
    double r, g, b;     /* 主色 */
    enum action act;
};

static struct card cards[N_ACT] = {
    { "相机",   "返回相机", 0.20, 0.80, 0.45, ACT_CAMERA },
    { "设置",   "网络 / 关于", 0.25, 0.55, 1.00, ACT_SETTINGS },
    { "浏览器", "上网",    0.90, 0.40, 0.70, ACT_BROWSER },
    { "相册",   "敬请期待", 1.00, 0.70, 0.20, ACT_GALLERY },
    { "工具",   "敬请期待", 0.70, 0.45, 1.00, ACT_TOOLS },
};

struct frame {
    struct wl_buffer *buf;
    void *map;
    int fd;
    bool busy;
};

struct app {
    struct wl_display *dsp;
    struct wl_registry *reg;
    struct wl_compositor *comp;
    struct wl_shm *shm;
    struct xdg_wm_base *wm;
    struct wl_output *out;
    struct wl_surface *surf;
    struct xdg_surface *xsurf;
    struct xdg_toplevel *top;
    bool configured;
    struct frame fr[3];
    size_t px_size;
    int nxt;
    bool pending;

    int tfd;
    int raw_x, raw_y;
    bool down, release;
    pid_t browser_pid;      /* >0 表示浏览器会话子进程在跑 */
    int64_t start_ms;       /* 启动时刻，用于启动后忽略残留触摸 */

    int pressed;            /* 正在按压的卡片下标，-1 无 */
    char toast[128];        /* 底部提示 */
    int64_t toast_until;

    enum screen scr;        /* 当前屏 */
    /* WiFi 页 */
    struct net nets[MAXNET];
    int nnet;
    enum wstate ws;
    int64_t ws_t0;
    char wstatus[96];       /* 状态行：UP ssid ip / DOWN */
    bool joining;           /* 正在输入密码 */
    char join_ssid[64];
    char join_sec[8];
    char pw[65];
    int pwlen;
    bool shift, sym;
    char kbkey[16];         /* 刚按下的键（反馈） */
    int64_t kbkey_until;

    bool browser_prompt;    /* 浏览器键盘方式选择框 */
    bool run;
};

static struct app *g;

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
static void on_sig(int s) { (void)s; if (g) g->run = false; }
static void redraw(struct app *a);

/* ---------- Wayland ---------- */
static void wm_ping(void *d, struct xdg_wm_base *m, uint32_t serial)
{ (void)d; xdg_wm_base_pong(m, serial); }
static const struct xdg_wm_base_listener wm_l = { wm_ping };
static void top_configure(void *d, struct xdg_toplevel *t,
                          int32_t w, int32_t h, struct wl_array *states)
{ (void)d; (void)t; (void)w; (void)h; (void)states; }
static void top_close(void *d, struct xdg_toplevel *t)
{ (void)t; ((struct app *)d)->run = false; }
static void top_bounds(void *d, struct xdg_toplevel *t, int32_t w, int32_t h)
{ (void)d; (void)t; (void)w; (void)h; }
static void top_caps(void *d, struct xdg_toplevel *t, struct wl_array *c)
{ (void)d; (void)t; (void)c; }
static const struct xdg_toplevel_listener top_l = {
    top_configure, top_close, top_bounds, top_caps
};
static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial)
{
    struct app *a = d;
    xdg_surface_ack_configure(xs, serial);
    a->configured = true;
}
static const struct xdg_surface_listener xs_l = { xs_configure };
static void reg_g(void *d, struct wl_registry *r, uint32_t name,
                  const char *iface, uint32_t ver)
{
    struct app *a = d;
    if (!strcmp(iface, "wl_compositor"))
        a->comp = wl_registry_bind(r, name, &wl_compositor_interface, ver > 4 ? 4 : ver);
    else if (!strcmp(iface, "wl_shm"))
        a->shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    else if (!strcmp(iface, "xdg_wm_base"))
        a->wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
    else if (!strcmp(iface, "wl_output") && !a->out)
        a->out = wl_registry_bind(r, name, &wl_output_interface, ver > 3 ? 3 : ver);
}
static void reg_rm(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_l = { reg_g, reg_rm };

static int shm_fd(size_t sz)
{
    char p[] = "/tmp/desktop-ui-XXXXXX";
    int fd = mkstemp(p);
    if (fd < 0) return -1;
    unlink(p);
    if (ftruncate(fd, (off_t)sz) < 0) { close(fd); return -1; }
    return fd;
}
static void buf_rel(void *d, struct wl_buffer *b)
{
    (void)b;
    struct frame *f = d;
    f->busy = false;
    if (g && g->pending) redraw(g);
}
static const struct wl_buffer_listener buf_l = { buf_rel };

static int wl_init(struct app *a)
{
    a->dsp = wl_display_connect(NULL);
    for (int i = 0; !a->dsp && i < 10; i++) { usleep(500000); a->dsp = wl_display_connect(NULL); }
    if (!a->dsp) return -1;
    a->reg = wl_display_get_registry(a->dsp);
    wl_registry_add_listener(a->reg, &reg_l, a);
    wl_display_roundtrip(a->dsp);
    if (!a->comp || !a->shm || !a->wm || !a->out) return -1;

    a->px_size = (size_t)WIDTH * HEIGHT * 4;
    for (int i = 0; i < 3; i++) {
        struct frame *f = &a->fr[i];
        f->fd = shm_fd(a->px_size);
        if (f->fd < 0) return -1;
        f->map = mmap(NULL, a->px_size, PROT_READ | PROT_WRITE, MAP_SHARED, f->fd, 0);
        if (f->map == MAP_FAILED) return -1;
        struct wl_shm_pool *pool = wl_shm_create_pool(a->shm, f->fd, (int)a->px_size);
        f->buf = wl_shm_pool_create_buffer(pool, 0, WIDTH, HEIGHT, WIDTH * 4,
                                           WL_SHM_FORMAT_ARGB8888);
        wl_buffer_add_listener(f->buf, &buf_l, f);
        wl_shm_pool_destroy(pool);
    }

    a->surf = wl_compositor_create_surface(a->comp);
    xdg_wm_base_add_listener(a->wm, &wm_l, a);
    a->xsurf = xdg_wm_base_get_xdg_surface(a->wm, a->surf);
    xdg_surface_add_listener(a->xsurf, &xs_l, a);
    a->top = xdg_surface_get_toplevel(a->xsurf);
    xdg_toplevel_add_listener(a->top, &top_l, a);
    xdg_toplevel_set_title(a->top, "desktop-ui");
    xdg_toplevel_set_app_id(a->top, "desktop-ui");
    xdg_toplevel_set_fullscreen(a->top, a->out);
    wl_surface_commit(a->surf);
    wl_display_roundtrip(a->dsp);
    redraw(a);
    wl_display_roundtrip(a->dsp);
    return 0;
}

/* ---------- 绘制 ---------- */
static void txt_ex(cairo_t *cr, const char *s, double x, double y, double sz,
                   cairo_font_weight_t wt, double r, double g, double b)
{
    cairo_select_font_face(cr, "HYWenHei", CAIRO_FONT_SLANT_NORMAL, wt);
    cairo_set_font_size(cr, sz);
    cairo_set_source_rgb(cr, r, g, b);
    cairo_move_to(cr, x, y);
    cairo_show_text(cr, s);
}
static void ctr(cairo_t *cr, const char *s, double cx, double cy, double sz,
                cairo_font_weight_t wt, double r, double g, double b)
{
    cairo_text_extents_t e;
    cairo_select_font_face(cr, "HYWenHei", CAIRO_FONT_SLANT_NORMAL, wt);
    cairo_set_font_size(cr, sz);
    cairo_text_extents(cr, s, &e);
    txt_ex(cr, s, cx - e.width / 2.0 - e.x_bearing, cy - e.height / 2.0 - e.y_bearing,
           sz, wt, r, g, b);
}
static void rrect(cairo_t *cr, double x, double y, double w, double h, double r)
{
    if (w < 2 * r) r = w / 2;
    if (h < 2 * r) r = h / 2;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
    cairo_close_path(cr);
}

static void card_xy(int i, double *x, double *y)
{
    *x = MARGIN + (i % COLS) * (CARD_W + GAP);
    *y = HDR_H + (i / COLS) * (CARD_H + GAP);
}

/* ---------- WiFi 后端（脚本异步，结果文件轮询） ---------- */
static void wifi_read_status(struct app *a)
{
    a->wstatus[0] = '\0';
    FILE *p = popen("/mnt/media_rw/emulated/StoryCam/wifi-status.sh", "r");
    if (p) {
        if (!fgets(a->wstatus, sizeof a->wstatus, p)) a->wstatus[0] = '\0';
        pclose(p);
    }
    a->wstatus[strcspn(a->wstatus, "\r\n")] = 0;
    if (!a->wstatus[0] || !strncmp(a->wstatus, "DOWN", 4)) {
        snprintf(a->wstatus, sizeof a->wstatus, "未连接");
    } else if (!strncmp(a->wstatus, "UP ", 3)) {
        char tmp[96];
        snprintf(tmp, sizeof tmp, "已连接 %s", a->wstatus + 3);
        snprintf(a->wstatus, sizeof a->wstatus, "%s", tmp);
    }
}

static void wifi_read_scan(struct app *a)
{
    a->nnet = 0;
    FILE *f = fopen("/tmp/wifi-scan.out", "r");
    if (!f) return;
    char line[160];
    if (!fgets(line, sizeof line, f)) { fclose(f); return; }
    while (a->nnet < MAXNET && fgets(line, sizeof line, f)) {
        char *p1 = strchr(line, '|'), *p2 = p1 ? strchr(p1 + 1, '|') : NULL;
        if (!p1 || !p2) continue;
        *p1 = 0; *p2 = 0;
        /* 跳过空/隐藏 SSID（含 \x00 填充的） */
        if (!line[0] || (unsigned char)line[0] < 0x20) continue;
        snprintf(a->nets[a->nnet].ssid, sizeof a->nets[0].ssid, "%s", line);
        a->nets[a->nnet].dbm = atoi(p1 + 1);
        snprintf(a->nets[a->nnet].sec, sizeof a->nets[0].sec, "%s", p2 + 1);
        a->nets[a->nnet].sec[strcspn(a->nets[a->nnet].sec, "\r\n")] = 0;
        a->nnet++;
    }
    fclose(f);
}

static void wifi_spawn(struct app *a, const char *script, const char *a1, const char *a2)
{
    pid_t pid = fork();
    if (pid < 0) return;
    if (pid == 0) {
        char path[128];
        snprintf(path, sizeof path, "/mnt/media_rw/emulated/StoryCam/%s", script);
        if (a1 && a2) execl(path, path, a1, a2, (char *)NULL);
        else if (a1) execl(path, path, a1, (char *)NULL);
        else execl(path, path, (char *)NULL);
        _exit(127);
    }
    (void)a;
}

static void draw_home(cairo_t *cr, struct app *a);
static void draw_settings(cairo_t *cr, struct app *a);
static void draw_wifi(cairo_t *cr, struct app *a);
static void draw_join(cairo_t *cr, struct app *a);
static void toast_show(struct app *a, const char *s);

static void draw_home(cairo_t *cr, struct app *a)
{
    cairo_set_source_rgb(cr, 0.05, 0.06, 0.09);
    cairo_paint(cr);

    /* 顶栏 */
    txt_ex(cr, "桌面", MARGIN, 42, 28, CAIRO_FONT_WEIGHT_BOLD, 0.96, 0.96, 0.98);
    /* EXIT 按钮 */
    double ex = WIDTH - MARGIN - EXIT_W, ey = 12;
    cairo_set_source_rgba(cr, 1, 1, 1, 0.12);
    rrect(cr, ex, ey, EXIT_W, EXIT_H, 10);
    cairo_fill(cr);
    ctr(cr, "退出", ex + EXIT_W / 2, ey + EXIT_H / 2 + 1, 22,
        CAIRO_FONT_WEIGHT_BOLD, 0.95, 0.95, 0.97);

    /* 卡片 */
    for (int i = 0; i < N_ACT; i++) {
        double x, y;
        card_xy(i, &x, &y);
        bool press = (a->pressed == i);
        double sc = press ? 0.97 : 1.0;
        double cx = x + CARD_W / 2, cy = y + CARD_H / 2;
        double w = CARD_W * sc, h = CARD_H * sc;
        double dx = cx - w / 2, dy = cy - h / 2;
        /* 色条 + 卡底 */
        cairo_set_source_rgba(cr, cards[i].r, cards[i].g, cards[i].b, press ? 0.95 : 0.85);
        rrect(cr, dx, dy, w, h, 20);
        cairo_fill(cr);
        cairo_set_source_rgba(cr, 0, 0, 0, 0.35);
        rrect(cr, dx, dy + h - 64, w, 64, 20);
        cairo_fill(cr);
        /* 字 */
        ctr(cr, cards[i].label, cx, cy - 8, 30, CAIRO_FONT_WEIGHT_BOLD, 1, 1, 1);
        ctr(cr, cards[i].sub, cx, cy + 32, 17, CAIRO_FONT_WEIGHT_NORMAL, 1, 1, 1);
    }

    /* toast */
    if (a->toast[0] && now_ms() < a->toast_until)
        ctr(cr, a->toast, WIDTH / 2, HEIGHT - 22, 18,
            CAIRO_FONT_WEIGHT_NORMAL, 1, 1, 1);
}

static void toast_show(struct app *a, const char *s)
{
    snprintf(a->toast, sizeof a->toast, "%s", s);
    a->toast_until = now_ms() + 1800;
}

/* 通用顶栏：标题 + 左Back（子屏） */
static void draw_topbar(cairo_t *cr, const char *title, bool back)
{
    if (back)
        txt_ex(cr, "< 返回", MARGIN, 42, 26, CAIRO_FONT_WEIGHT_BOLD, 0.7, 0.85, 1.0);
    txt_ex(cr, title, back ? MARGIN + 130 : MARGIN, 42, 28,
           CAIRO_FONT_WEIGHT_BOLD, 0.96, 0.96, 0.98);
}
static bool back_at(int x, int y)
{
    return x >= 0 && x < MARGIN + 120 && y >= 0 && y < HDR_H;
}

/* ---------- 设置页 ---------- */
#define SET_N 2
static const char *SET_LABEL[SET_N] = { "无线网络", "关于" };
static void set_row_y(int i, double *y) { *y = HDR_H + 12 + i * 84; }
#define SET_ROW_H 76

static void draw_settings(cairo_t *cr, struct app *a)
{
    cairo_set_source_rgb(cr, 0.05, 0.06, 0.09);
    cairo_paint(cr);
    draw_topbar(cr, "设置", true);
    for (int i = 0; i < SET_N; i++) {
        double y;
        set_row_y(i, &y);
        cairo_set_source_rgba(cr, 1, 1, 1, 0.08);
        rrect(cr, MARGIN, y, WIDTH - MARGIN * 2, SET_ROW_H, 14);
        cairo_fill(cr);
        txt_ex(cr, SET_LABEL[i], MARGIN + 24, y + 46, 26,
               CAIRO_FONT_WEIGHT_BOLD, 0.95, 0.95, 0.97);
        if (i == 0) {
            char sub[96];
            snprintf(sub, sizeof sub, "%s", a->wstatus[0] ? a->wstatus : "未连接");
            txt_ex(cr, sub, MARGIN + 200, y + 46, 20,
                   CAIRO_FONT_WEIGHT_NORMAL, 0.55, 0.9, 0.6);
        } else {
            txt_ex(cr, "版本 v0.3", MARGIN + 200, y + 46, 20,
                   CAIRO_FONT_WEIGHT_NORMAL, 0.6, 0.62, 0.68);
        }
        txt_ex(cr, ">", WIDTH - MARGIN - 30, y + 46, 26,
               CAIRO_FONT_WEIGHT_NORMAL, 0.5, 0.5, 0.55);
    }
    if (a->toast[0] && now_ms() < a->toast_until)
        ctr(cr, a->toast, WIDTH / 2, HEIGHT - 22, 18,
            CAIRO_FONT_WEIGHT_NORMAL, 1, 1, 1);
}
static int set_at(int x, int y)
{
    if (x < MARGIN || x >= WIDTH - MARGIN) return -1;
    for (int i = 0; i < SET_N; i++) {
        double ry;
        set_row_y(i, &ry);
        if (y >= ry && y < ry + SET_ROW_H) return i;
    }
    return -1;
}

/* ---------- WiFi 页 ---------- */
#define WIFI_BTN_Y 64
#define WIFI_BTN_H 52
#define WIFI_LIST_Y 132
#define WIFI_ROW_H  52
#define WIFI_MAXSHOW 5

static void draw_wifi(cairo_t *cr, struct app *a)
{
    cairo_set_source_rgb(cr, 0.05, 0.06, 0.09);
    cairo_paint(cr);
    draw_topbar(cr, "无线网络", true);
    /* 状态行 */
    txt_ex(cr, a->wstatus[0] ? a->wstatus : "未连接", MARGIN + 130 + 90, 42, 18,
           CAIRO_FONT_WEIGHT_NORMAL, 0.55, 0.9, 0.6);
    /* 按钮：Scan / Off */
    cairo_set_source_rgba(cr, 0.25, 0.55, 1.0, 0.9);
    rrect(cr, MARGIN, WIFI_BTN_Y, 200, WIFI_BTN_H, 12);
    cairo_fill(cr);
    const char *scan_txt = (a->ws == WS_SCANNING) ? "扫描中..." : "扫描";
    ctr(cr, scan_txt, MARGIN + 100, WIFI_BTN_Y + WIFI_BTN_H / 2 + 1, 22,
        CAIRO_FONT_WEIGHT_BOLD, 1, 1, 1);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.12);
    rrect(cr, MARGIN + 216, WIFI_BTN_Y, 200, WIFI_BTN_H, 12);
    cairo_fill(cr);
    ctr(cr, "断开", MARGIN + 316, WIFI_BTN_Y + WIFI_BTN_H / 2 + 1, 22,
        CAIRO_FONT_WEIGHT_BOLD, 0.9, 0.9, 0.92);
    if (a->ws == WS_CONNECTING)
        ctr(cr, "连接中...", WIDTH / 2, WIFI_BTN_Y + WIFI_BTN_H / 2, 20,
            CAIRO_FONT_WEIGHT_NORMAL, 1, 0.85, 0.4);
    /* 网络列表 */
    int n = a->nnet < WIFI_MAXSHOW ? a->nnet : WIFI_MAXSHOW;
    for (int i = 0; i < n; i++) {
        double y = WIFI_LIST_Y + i * (WIFI_ROW_H + 6);
        cairo_set_source_rgba(cr, 1, 1, 1, 0.07);
        rrect(cr, MARGIN, y, WIDTH - MARGIN * 2, WIFI_ROW_H, 10);
        cairo_fill(cr);
        char ss[56];
        snprintf(ss, sizeof ss, "%.40s", a->nets[i].ssid);
        txt_ex(cr, ss, MARGIN + 16, y + 34, 22, CAIRO_FONT_WEIGHT_BOLD, 0.95, 0.95, 0.97);
        char info[48];
        snprintf(info, sizeof info, "%d dBm  %s", a->nets[i].dbm, a->nets[i].sec);
        txt_ex(cr, info, MARGIN + 380, y + 34, 19, CAIRO_FONT_WEIGHT_NORMAL, 0.6, 0.65, 0.72);
    }
    if (a->nnet == 0 && a->ws != WS_SCANNING)
        ctr(cr, "点“扫描”搜索网络", WIDTH / 2, 260, 20,
            CAIRO_FONT_WEIGHT_NORMAL, 0.55, 0.57, 0.62);
    if (a->toast[0] && now_ms() < a->toast_until)
        ctr(cr, a->toast, WIDTH / 2, HEIGHT - 22, 18,
            CAIRO_FONT_WEIGHT_NORMAL, 1, 1, 1);
}

/* ---------- 密码输入 + 软键盘 ---------- */
#define JOIN_HDR_H 52
#define PW_Y       56
#define PW_H       48

static void kb_geom(int row, int col, double *x, double *y)
{
    *x = KB_X0 + col * (KB_W + KB_GAP);
    *y = KB_Y0 + row * (KB_H + KB_GAP);
}

static void draw_join(cairo_t *cr, struct app *a)
{
    cairo_set_source_rgb(cr, 0.05, 0.06, 0.09);
    cairo_paint(cr);
    txt_ex(cr, "< 返回", MARGIN, 36, 24, CAIRO_FONT_WEIGHT_BOLD, 0.7, 0.85, 1.0);
    char ss[72];
    snprintf(ss, sizeof ss, "%.40s", a->join_ssid);
    txt_ex(cr, ss, MARGIN + 130, 36, 24, CAIRO_FONT_WEIGHT_BOLD, 0.96, 0.96, 0.98);
    /* 密码框 */
    cairo_set_source_rgba(cr, 1, 1, 1, 0.10);
    rrect(cr, MARGIN, PW_Y, WIDTH - MARGIN * 2, PW_H, 10);
    cairo_fill(cr);
    char masked[70];
    int n = a->pwlen < 60 ? a->pwlen : 60;
    memset(masked, '*', (size_t)n);
    masked[n] = 0;
    txt_ex(cr, n ? masked : "输入密码...", MARGIN + 16, PW_Y + 33, 22,
           CAIRO_FONT_WEIGHT_NORMAL, n ? 0.95 : 0.45, n ? 0.95 : 0.47, n ? 0.97 : 0.5);
    /* 键 */
    const char *(*tab)[10] = a->sym ? (const char *(*)[10])KB_SYM : (const char *(*)[10])KB_ABC;
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 10; c++) {
            double x, y;
            kb_geom(r, c, &x, &y);
            const char *k = tab[r][c];
            bool hl = !strcmp(a->kbkey, k) && now_ms() < a->kbkey_until;
            if ((r == 3 && c == 0) || (r == 2 && c == 9))
                cairo_set_source_rgba(cr, 0.35, 0.4, 0.55, hl ? 1.0 : 0.85);
            else
                cairo_set_source_rgba(cr, 1, 1, 1, hl ? 0.45 : 0.16);
            rrect(cr, x, y, KB_W, KB_H, 8);
            cairo_fill(cr);
            char disp[8];
            if (!strcmp(k, "Del")) snprintf(disp, sizeof disp, "删除");
            else if (!strcmp(k, "Shift")) snprintf(disp, sizeof disp, "大写");
            else snprintf(disp, sizeof disp, "%s", k);
            if (r < 2 || (r == 2 && c < 9)) {
                char ch = k[0];
                if (!a->sym && a->shift && ch >= 'a' && ch <= 'z') {
                    disp[0] = (char)(ch - 32); disp[1] = 0;
                }
            }
            ctr(cr, disp, x + KB_W / 2, y + KB_H / 2 + 1, 21,
                CAIRO_FONT_WEIGHT_BOLD, 1, 1, 1);
        }
    }
    /* 底行：模式切换 / 空格 / 连接 */
    double y = KB_Y0 + 4 * (KB_H + KB_GAP);
    cairo_set_source_rgba(cr, 0.35, 0.4, 0.55, 0.85);
    rrect(cr, KB_X0, y, KB_W, KB_H, 8);
    cairo_fill(cr);
    ctr(cr, a->sym ? "字母" : "符号", KB_X0 + KB_W / 2, y + KB_H / 2 + 1, 20,
        CAIRO_FONT_WEIGHT_BOLD, 1, 1, 1);
    double sx = KB_X0 + KB_W + KB_GAP, sw = KB_W * 6 + KB_GAP * 5;
    cairo_set_source_rgba(cr, 1, 1, 1, 0.16);
    rrect(cr, sx, y, sw, KB_H, 8);
    cairo_fill(cr);
    ctr(cr, "空格", sx + sw / 2, y + KB_H / 2 + 1, 20,
        CAIRO_FONT_WEIGHT_NORMAL, 0.8, 0.8, 0.82);
    double jx = sx + sw + KB_GAP, jw = WIDTH - KB_X0 - jx;
    bool conn = (a->ws == WS_CONNECTING);
    cairo_set_source_rgba(cr, 0.2, 0.7, 0.4, conn ? 0.4 : 0.9);
    rrect(cr, jx, y, jw, KB_H, 8);
    cairo_fill(cr);
    ctr(cr, conn ? "…" : "连接", jx + jw / 2, y + KB_H / 2 + 1, 22,
        CAIRO_FONT_WEIGHT_BOLD, 1, 1, 1);
    if (a->toast[0] && now_ms() < a->toast_until)
        ctr(cr, a->toast, WIDTH / 2, HEIGHT - 14, 16,
            CAIRO_FONT_WEIGHT_NORMAL, 1, 0.85, 0.5);
}

/* 总分发 */
/* 触摸位点指示圈（跟手） */
static void draw_touch_dot(cairo_t *cr, struct app *a)
{
    if (!a->down) return;
    double x = a->raw_y * WIDTH / 712.0;
    double y = (HEIGHT - 1) - a->raw_x * HEIGHT / 400.0;
    cairo_set_source_rgba(cr, 0.30, 0.70, 1.0, 0.30);
    cairo_arc(cr, x, y, 20, 0, 2 * M_PI);
    cairo_fill(cr);
    cairo_set_source_rgba(cr, 0.30, 0.70, 1.0, 0.95);
    cairo_set_line_width(cr, 2.5);
    cairo_arc(cr, x, y, 20, 0, 2 * M_PI);
    cairo_stroke(cr);
}

static void draw_browser_prompt(cairo_t *cr)
{
    cairo_set_source_rgba(cr, 0, 0, 0, 0.55);
    cairo_rectangle(cr, 0, 0, WIDTH, HEIGHT);
    cairo_fill(cr);
    cairo_set_source_rgba(cr, 0.13, 0.15, 0.18, 0.99);
    rrect(cr, DLG_X, DLG_Y, DLG_W, DLG_H, 18);
    cairo_fill(cr);

    ctr(cr, "选择浏览器键盘方式", WIDTH / 2, DLG_Y + 38, 24,
        CAIRO_FONT_WEIGHT_BOLD, 1, 1, 1);

    cairo_set_source_rgba(cr, 0.25, 0.55, 1.0, 0.92);
    rrect(cr, DLG_BTN_X, DLG_A_Y, DLG_BTN_W, DLG_BTN_H, 12);
    cairo_fill(cr);
    ctr(cr, "内置键盘（网页叠加）", WIDTH / 2, DLG_A_Y + DLG_BTN_H / 2 + 1, 22,
        CAIRO_FONT_WEIGHT_BOLD, 1, 1, 1);

    cairo_set_source_rgba(cr, 0.30, 0.72, 0.45, 0.92);
    rrect(cr, DLG_BTN_X, DLG_B_Y, DLG_BTN_W, DLG_BTN_H, 12);
    cairo_fill(cr);
    ctr(cr, "独立键盘（底部悬浮）", WIDTH / 2, DLG_B_Y + DLG_BTN_H / 2 + 1, 22,
        CAIRO_FONT_WEIGHT_BOLD, 1, 1, 1);

    ctr(cr, "点空白处取消", WIDTH / 2, DLG_Y + DLG_H - 12, 15,
        CAIRO_FONT_WEIGHT_NORMAL, 0.80, 0.82, 0.86);
}

static void draw_ui(cairo_t *cr, struct app *a)
{
    if (a->scr == SCR_SETTINGS) draw_settings(cr, a);
    else if (a->scr == SCR_WIFI) {
        if (a->joining) draw_join(cr, a);
        else draw_wifi(cr, a);
    } else draw_home(cr, a);
    draw_touch_dot(cr, a);
    if (a->browser_prompt) draw_browser_prompt(cr);
}

static void redraw(struct app *a)
{
    struct frame *f = NULL;
    for (int i = 0; i < 3; i++) {
        int idx = (a->nxt + i) % 3;
        if (!a->fr[idx].busy) { f = &a->fr[idx]; a->nxt = (idx + 1) % 3; break; }
    }
    if (!f) { a->pending = true; return; }
    a->pending = false;
    f->busy = true;
    cairo_surface_t *cs = cairo_image_surface_create_for_data(
        (unsigned char *)f->map, CAIRO_FORMAT_ARGB32, WIDTH, HEIGHT, WIDTH * 4);
    cairo_t *cr = cairo_create(cs);
    draw_ui(cr, a);
    cairo_destroy(cr);
    cairo_surface_flush(cs);
    cairo_surface_write_to_png(cs, "/tmp/desktop-self.png");
    cairo_surface_destroy(cs);
    if (!a->configured) { f->busy = false; return; }
    wl_surface_attach(a->surf, f->buf, 0, 0);
    wl_surface_damage(a->surf, 0, 0, WIDTH, HEIGHT);
    wl_surface_commit(a->surf);
    wl_display_flush(a->dsp);
}

/* ---------- 触摸 ---------- */
static int card_at(int x, int y)
{
    for (int i = 0; i < N_ACT; i++) {
        double cx, cy;
        card_xy(i, &cx, &cy);
        if (x >= cx && x < cx + CARD_W && y >= cy && y < cy + CARD_H) return i;
    }
    return -1;
}
static bool exit_at(int x, int y)
{
    return x >= WIDTH - MARGIN - EXIT_W && y >= 0 && y < HDR_H;
}

static void spawn_browser(struct app *a, const char *path)
{
    if (a->tfd >= 0) ioctl(a->tfd, EVIOCGRAB, 0);
    pid_t pid = fork();
    if (pid == 0) {
        execl(path, path, (char *)NULL);
        _exit(127);
    }
    a->browser_pid = (pid > 0) ? pid : 0;
    snprintf(a->toast, sizeof a->toast,
             pid > 0 ? "正在启动浏览器..." : "浏览器启动失败");
    a->toast_until = now_ms() + 1500;
    a->browser_prompt = false;
}

static void do_action(struct app *a, enum action act)
{
    switch (act) {
    case ACT_CAMERA:
        /* 回原生：直接退出，main 退出路径拉起 DJI 服务 */
        snprintf(a->toast, sizeof a->toast, "返回相机...");
        a->run = false;
        break;
    case ACT_SETTINGS:
        a->scr = SCR_SETTINGS;
        wifi_read_status(a);
        break;
    case ACT_BROWSER:
        /* 弹出选择：内置键盘(overlay) 还是 独立键盘(osk) */
        a->browser_prompt = true;
        break;
    case ACT_GALLERY:
        snprintf(a->toast, sizeof a->toast, "相册：敬请期待");
        break;
    case ACT_TOOLS:
        snprintf(a->toast, sizeof a->toast, "工具：敬请期待");
        break;
    default:
        break;
    }
    a->toast_until = now_ms() + 1500;
    fprintf(stderr, "desktop-ui: action=%d toast=%s\n", act, a->toast);
}

static void join_key(struct app *a, const char *k)
{
    snprintf(a->kbkey, sizeof a->kbkey, "%s", k);
    a->kbkey_until = now_ms() + 150;
    if (!strcmp(k, "Del")) {
        if (a->pwlen > 0) a->pw[--a->pwlen] = 0;
    } else if (!strcmp(k, "Shift")) {
        a->shift = !a->shift;
    } else if (!strcmp(k, "space")) {
        if (a->pwlen < (int)sizeof a->pw - 1) a->pw[a->pwlen++] = ' ';
    } else if (!strcmp(k, "Join")) {
        if (a->pwlen == 0 && strcmp(a->join_sec, "OPEN") == 0) {
            a->ws = WS_CONNECTING; a->ws_t0 = now_ms();
            remove("/tmp/wifi-conn.out");
            wifi_spawn(a, "wifi-connect.sh", a->join_ssid, "");
            a->joining = false;
            toast_show(a, "连接中...");
        } else if (a->pwlen == 0) {
            toast_show(a, "请输入密码");
        } else if (strcmp(a->join_sec, "OPEN") != 0 && a->pwlen < 8) {
            toast_show(a, "密码至少 8 位");
        } else {
            a->pw[a->pwlen] = 0;
            a->ws = WS_CONNECTING; a->ws_t0 = now_ms();
            remove("/tmp/wifi-conn.out");
            wifi_spawn(a, "wifi-connect.sh", a->join_ssid, a->pw);
            a->pwlen = 0; a->pw[0] = 0;
            a->joining = false;
            toast_show(a, "连接中...");
        }
        return;
    } else if (!strcmp(k, "ABC") || !strcmp(k, "Sym")) {
        a->sym = !a->sym;
    } else if (strlen(k) == 1) {
        char c = k[0];
        if (!a->sym && a->shift && c >= 'a' && c <= 'z') c = (char)(c - 32);
        if (a->pwlen < (int)sizeof a->pw - 1) a->pw[a->pwlen++] = c;
        if (a->shift && !a->sym) a->shift = false;  /* 一次性 Shift */
    }
    redraw(a);
}

static void release_tap(struct app *a, int rx, int ry)
{
    int x = ry * WIDTH / 712;
    int y = (HEIGHT - 1) - rx * HEIGHT / 400;
    if (x < 0) x = 0; if (x >= WIDTH)  x = WIDTH - 1;
    if (y < 0) y = 0; if (y >= HEIGHT) y = HEIGHT - 1;
    fprintf(stderr, "desktop-ui: raw=%d,%d logical=%d,%d scr=%d\n", rx, ry, x, y, a->scr);

    /* 启动后 2s 内忽略触摸（防启动前残留事件误触卡片） */
    if (now_ms() - a->start_ms < 2000) return;

    /* ---- 浏览器键盘方式选择框 ---- */
    if (a->browser_prompt) {
        if (x >= DLG_BTN_X && x < DLG_BTN_X + DLG_BTN_W &&
            y >= DLG_A_Y && y < DLG_A_Y + DLG_BTN_H) {
            spawn_browser(a, "/data/storycam-browser.sh");
            redraw(a);
            return;
        }
        if (x >= DLG_BTN_X && x < DLG_BTN_X + DLG_BTN_W &&
            y >= DLG_B_Y && y < DLG_B_Y + DLG_BTN_H) {
            spawn_browser(a, "/data/storycam-osk.sh");
            redraw(a);
            return;
        }
        a->browser_prompt = false;      /* tap outside cancels */
        redraw(a);
        return;
    }

    if (exit_at(x, y)) { a->run = false; return; }

    /* ---- 密码键盘屏 ---- */
    if (a->scr == SCR_WIFI && a->joining) {
        if (back_at(x, y)) { a->joining = false; a->pwlen = 0; a->pw[0] = 0; redraw(a); return; }
        /* 字符区 4 行 */
        for (int r = 0; r < 4; r++) {
            for (int c = 0; c < 10; c++) {
                double kx, ky;
                kb_geom(r, c, &kx, &ky);
                if (x >= kx && x < kx + KB_W && y >= ky && y < ky + KB_H) {
                    join_key(a, (a->sym ? (const char *)KB_SYM[r][c] : (const char *)KB_ABC[r][c]));
                    return;
                }
            }
        }
        /* 底行：mode / space / join */
        double by = KB_Y0 + 4 * (KB_H + KB_GAP);
        if (y >= by && y < by + KB_H) {
            if (x >= KB_X0 && x < KB_X0 + KB_W) { join_key(a, a->sym ? "ABC" : "Sym"); return; }
            double sx = KB_X0 + KB_W + KB_GAP, sw = KB_W * 6 + KB_GAP * 5;
            if (x >= sx && x < sx + sw) { join_key(a, "space"); return; }
            double jx = sx + sw + KB_GAP;
            if (x >= jx && x < WIDTH - KB_X0) { join_key(a, "Join"); return; }
        }
        return;
    }

    /* ---- WiFi 列表屏 ---- */
    if (a->scr == SCR_WIFI) {
        if (back_at(x, y)) { a->scr = SCR_SETTINGS; redraw(a); return; }
        if (y >= WIFI_BTN_Y && y < WIFI_BTN_Y + WIFI_BTN_H && x >= MARGIN && x < MARGIN + 200) {
            if (a->ws != WS_SCANNING) {
                a->ws = WS_SCANNING; a->ws_t0 = now_ms();
                remove("/tmp/wifi-scan.out");
                wifi_spawn(a, "wifi-scan.sh", NULL, NULL);
                toast_show(a, "扫描中...");
                redraw(a);
            }
            return;
        }
        if (y >= WIFI_BTN_Y && y < WIFI_BTN_Y + WIFI_BTN_H &&
            x >= MARGIN + 216 && x < MARGIN + 416) {
            if (a->ws != WS_CONNECTING) {
                wifi_spawn(a, "wifi-off.sh", NULL, NULL);
                a->nnet = 0;
                wifi_read_status(a);
                toast_show(a, "已断开");
                redraw(a);
            }
            return;
        }
        int n = a->nnet < WIFI_MAXSHOW ? a->nnet : WIFI_MAXSHOW;
        for (int i = 0; i < n; i++) {
            double ry = WIFI_LIST_Y + i * (WIFI_ROW_H + 6);
            if (y >= ry && y < ry + WIFI_ROW_H && x >= MARGIN && x < WIDTH - MARGIN) {
                snprintf(a->join_ssid, sizeof a->join_ssid, "%s", a->nets[i].ssid);
                snprintf(a->join_sec, sizeof a->join_sec, "%s", a->nets[i].sec);
                a->joining = true;
                a->pwlen = 0; a->pw[0] = 0;
                a->shift = false; a->sym = false;
                redraw(a);
                return;
            }
        }
        return;
    }

    /* ---- 设置屏 ---- */
    if (a->scr == SCR_SETTINGS) {
        if (back_at(x, y)) { a->scr = SCR_HOME; redraw(a); return; }
        int i = set_at(x, y);
        if (i == 0) {
            a->scr = SCR_WIFI;
            a->joining = false;
            wifi_read_status(a);
            redraw(a);
        } else if (i == 1) {
            toast_show(a, "desktop-ui v0.3 · kiosk 模式");
            redraw(a);
        }
        return;
    }

    /* ---- 首页 ---- */
    int i = card_at(x, y);
    if (i >= 0) {
        a->pressed = i;
        redraw(a);
        a->pressed = -1;
        do_action(a, cards[i].act);
        redraw(a);
    }
}
static void read_touch(struct app *a)
{
    struct input_event ev[32];
    ssize_t n;
    while ((n = read(a->tfd, ev, sizeof ev)) > 0) {
        size_t c = (size_t)n / sizeof ev[0];
        for (size_t i = 0; i < c; i++) {
            if (ev[i].type == EV_ABS && ev[i].code == ABS_MT_POSITION_X) a->raw_x = ev[i].value;
            else if (ev[i].type == EV_ABS && ev[i].code == ABS_MT_POSITION_Y) a->raw_y = ev[i].value;
            else if (ev[i].type == EV_ABS && ev[i].code == ABS_MT_TRACKING_ID) {
                if (ev[i].value >= 0) a->down = true;
                else if (a->down) { a->down = false; a->release = true; }
            } else if (ev[i].type == EV_SYN && ev[i].code == SYN_REPORT) {
                if (a->release) {
                    a->release = false;
                    release_tap(a, a->raw_x, a->raw_y);
                    redraw(a);
                } else if (a->down) {
                    redraw(a);   /* 跟手指示圈 */
                }
            }
        }
    }
}
static int open_touch(void)
{
    char p[64], nm[256];
    for (int i = 0; i < 32; i++) {
        snprintf(p, sizeof p, "/dev/input/event%d", i);
        int fd = open(p, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        memset(nm, 0, sizeof nm);
        if (ioctl(fd, EVIOCGNAME(sizeof nm), nm) >= 0 && !strcmp(nm, TOUCH))
            return fd;
        close(fd);
    }
    errno = ENODEV;
    return -1;
}
static void cleanup(struct app *a)
{
    if (a->tfd >= 0) { ioctl(a->tfd, EVIOCGRAB, 0); close(a->tfd); }
    for (int i = 0; i < 3; i++) {
        if (a->fr[i].buf) wl_buffer_destroy(a->fr[i].buf);
        if (a->fr[i].map && a->fr[i].map != MAP_FAILED) munmap(a->fr[i].map, a->px_size);
        if (a->fr[i].fd >= 0) close(a->fr[i].fd);
    }
    if (a->top) xdg_toplevel_destroy(a->top);
    if (a->xsurf) xdg_surface_destroy(a->xsurf);
    if (a->surf) wl_surface_destroy(a->surf);
    if (a->dsp) wl_display_disconnect(a->dsp);
}

int main(void)
{
    struct app a;
    memset(&a, 0, sizeof a);
    a.tfd = -1;
    for (int i = 0; i < 3; i++) a.fr[i].fd = -1;
    a.run = true;
    a.pressed = -1;
    g = &a;
    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGCHLD, SIG_DFL);

    if (wl_init(&a) < 0) {
        fprintf(stderr, "desktop-ui: wayland init failed: %s\n", strerror(errno));
        cleanup(&a);
        return 2;
    }
    a.tfd = open_touch();
    if (a.tfd < 0 || ioctl(a.tfd, EVIOCGRAB, 1) < 0)
        fprintf(stderr, "desktop-ui: touch grab failed: %s\n", strerror(errno));

    /* 排空启动前残留的触摸事件 */
    if (a.tfd >= 0) {
        struct input_event ev[64];
        while (read(a.tfd, ev, sizeof ev) > 0) { }
    }
    a.start_ms = now_ms();

    while (a.run) {
        struct pollfd fds[2] = {
            { wl_display_get_fd(a.dsp), POLLIN, 0 },
            { a.tfd, POLLIN, 0 },
        };
        wl_display_dispatch_pending(a.dsp);
        wl_display_flush(a.dsp);
        int rc = poll(fds, 2, 100);
        if (rc < 0 && errno != EINTR) break;
        if ((fds[0].revents & POLLIN) && wl_display_dispatch(a.dsp) < 0) break;
        if (a.tfd >= 0 && (fds[1].revents & POLLIN) && a.browser_pid == 0) read_touch(&a);
        if (a.browser_pid > 0) {
            int st;
            pid_t r = waitpid(a.browser_pid, &st, WNOHANG);
            if (r == a.browser_pid) {
                a.browser_pid = 0;
                if (a.tfd >= 0) ioctl(a.tfd, EVIOCGRAB, 1);
                redraw(&a);
            }
        }
        if (a.toast[0] && now_ms() >= a.toast_until) {
            a.toast[0] = '\0';
            redraw(&a);
        }
        /* ---- WiFi 异步状态机（文件轮询） ---- */
        if (a.scr == SCR_WIFI && a.ws != WS_IDLE) {
            int64_t el = now_ms() - a.ws_t0;
            if (a.ws == WS_SCANNING) {
                FILE *f = fopen("/tmp/wifi-scan.out", "r");
                char hdr[32] = "";
                if (f) { fgets(hdr, sizeof hdr, f); fclose(f); }
                hdr[strcspn(hdr, "\r\n")] = 0;
                if (!strncmp(hdr, "OK", 2)) {
                    a.ws = WS_IDLE;
                    wifi_read_scan(&a);
                    toast_show(&a, "扫描完成");
                    redraw(&a);
                } else if (!strncmp(hdr, "FAIL", 4) || el > 35000) {
                    a.ws = WS_IDLE;
                    toast_show(&a, el > 35000 ? "扫描超时" : "扫描失败");
                    redraw(&a);
                }
            } else if (a.ws == WS_CONNECTING) {
                FILE *f = fopen("/tmp/wifi-conn.out", "r");
                char hdr[64] = "";
                if (f) { fgets(hdr, sizeof hdr, f); fclose(f); }
                hdr[strcspn(hdr, "\r\n")] = 0;
                if (!strncmp(hdr, "OK", 2)) {
                    a.ws = WS_IDLE;
                    wifi_read_status(&a);
                    toast_show(&a, "已连接！");
                    redraw(&a);
                } else if (!strncmp(hdr, "FAIL", 4) || el > 50000) {
                    a.ws = WS_IDLE;
                    char msg[96];
                    if (hdr[0] && strncmp(hdr, "CONNECTING", 10))
                        snprintf(msg, sizeof msg, "失败：%.70s", hdr);
                    else
                        snprintf(msg, sizeof msg, "失败：超时");
                    wifi_read_status(&a);
                    toast_show(&a, msg);
                    redraw(&a);
                }
            }
        }
    }
    cleanup(&a);
    system("setsid /mnt/media_rw/emulated/StoryCam/kiosk-exit.sh >/tmp/kiosk-exit.log 2>&1 &");
    return 0;
}
