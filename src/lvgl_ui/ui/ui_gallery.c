/* 相册: folder browser + player.
 *
 * Playback runs in a child process (device/media-player.sh -> gst-play-1.0
 * under a PTY).  The UI never blocks: it polls /tmp/media.out for the position
 * and writes one key per line to /tmp/media.cmd for play/pause/seek/quit.
 * Video hands the screen over (waylandsink) while the desktop stays suspended,
 * exactly like a browser session, and resumes when the player exits. */
#include "ui.h"
#include "logic.h"
#include "ui_font.h"
#include "kit/kit.h"
#include "lvgl_port.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define SCR_W   712
#define SCR_H   400
#define MARGIN  18
#define TOP_H   K_HEAD_H      /* header 高度统一用 kit 的 66 */
#define ROW_H   42
#define MAX_ENT 48
#define MAX_LRC 24

#define SC          "/mnt/media_rw/emulated/StoryCam"
#define MEDIA_SH    SC "/media-player.sh"
#define MEDIA_OUT   "/tmp/media.out"
#define MEDIA_CMD   "/tmp/media.cmd"
#define MEDIA_PID   "/tmp/media.pid"

#define C_BG     0x000000
#define C_TEXT   0xF2F0EC
#define C_DIM    0x8C8880
#define C_ACCENT K_ACCENT
#define C_LINE   0x232019

/* ------------------------------- state ------------------------------- */
struct ent {
    char name[80];
    char path[300];
    int  is_dir;
    int  kind;                 /* 1 text, 2 image, 3 audio/video, 4 other */
    long size;
};

struct lrc { int ms; char text[96]; };

static lv_obj_t *scr_gal, *scr_play, *scr_video, *scr_text, *scr_image, *img_obj, *img_status;
static lv_img_dsc_t img_dsc;
static uint8_t *img_buf;
static int image_fd = -1, image_fill;
static pid_t image_pid;
static int image_zoom = 128;
static int pinch_last;
static int64_t last_img_tap;
static lv_obj_t *gal_list, *gal_path, *text_title, *text_body;
static lv_obj_t *play_title, *play_state, *play_bar, *play_time;
static lv_obj_t *play_lyric, *play_btn_pp;
static lv_timer_t *poll;
static lv_timer_t *vid_timer;       /* 25 ms frame pump, paused unless playing */
static lv_obj_t *info_modal;

/* ---- in-app video: frames arrive as raw BGRA over a pipe ---- */
#define VID_W 712
#define VID_H 400
#define FRAME_SZ (VID_W * VID_H * 4)
static int      vid_fd = -1;
static pid_t    vid_pid;
static int      vid_paused;
static uint8_t *vid_stage;          /* read buffer */
static uint8_t *vid_disp;           /* what LVGL draws */
static size_t   vid_fill;
static lv_obj_t *vid_img, *vid_btn_pp;
static lv_img_dsc_t vid_dsc, vid_dsc_alt;
static int vid_toggle;

static struct ent ents[MAX_ENT];
static int nent;
static char cur_dir[300] = "/mnt/media_rw/sd/DCIM";
static char open_path[300];
static int playing;
static int playing_video;
static int suspended_for_video;
static char playing_path[300];

static struct lrc lrc[MAX_LRC];
static int nlrc;
static int lrc_idx = -1;

/* ------------------------------ helpers ------------------------------ */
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

static lv_obj_t *mk_pill(lv_obj_t *p, int x, int y, int w, const char *txt, lv_event_cb_t cb)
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
    lv_obj_set_style_text_font(l, ui_font(17), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(0xCFCBC4), 0);
    lv_obj_center(l);
    return b;
}

static lv_obj_t *pill_text(lv_obj_t *pill)
{
    return lv_obj_get_child(pill, 0);
}

static int has_ext(const char *name, const char *const *ext, size_t n)
{
    const char *dot = strrchr(name, '.');
    if (!dot) return 0;
    for (size_t i = 0; i < n; i++)
        if (!strcasecmp(dot, ext[i])) return 1;
    return 0;
}

static int is_audio(const char *name)
{
    static const char *const EXT[] = { ".mp3", ".flac", ".wav", ".m4a", ".aac", ".ogg", ".opus" };
    return has_ext(name, EXT, sizeof EXT / sizeof EXT[0]);
}

static int is_video(const char *name)
{
    static const char *const EXT[] = { ".mp4", ".mov", ".mkv", ".avi", ".m4v", ".webm", ".ts", ".3gp" };
    return has_ext(name, EXT, sizeof EXT / sizeof EXT[0]);
}

static int is_image(const char *name)
{
    static const char *const EXT[] = { ".jpg", ".jpeg", ".png", ".bmp", ".gif", ".webp", ".heic" };
    return has_ext(name, EXT, sizeof EXT / sizeof EXT[0]);
}

static int is_text(const char *name)
{
    static const char *const EXT[] = { ".txt", ".md", ".log", ".json", ".csv", ".tsv", ".ini",
                                       ".cfg", ".conf", ".sh", ".py", ".lua", ".c", ".h", ".rs",
                                       ".js", ".css", ".html", ".xml", ".yaml", ".yml", ".toml",
                                       ".lrc", ".srt", ".nfo", ".go", ".zig" };
    return has_ext(name, EXT, sizeof EXT / sizeof EXT[0]);
}

static int is_media(const char *name) { return is_audio(name) || is_video(name); }

static void human_size(long b, char *out, size_t n)
{
    if (b >= 1024L * 1024 * 1024) snprintf(out, n, "%.1f GB", b / 1073741824.0);
    else if (b >= 1024 * 1024)    snprintf(out, n, "%.1f MB", b / 1048576.0);
    else if (b >= 1024)           snprintf(out, n, "%.0f KB", b / 1024.0);
    else                          snprintf(out, n, "%ld B", b);
}

static void fmt_time(int ms, char *out, size_t n)
{
    if (ms < 0) { snprintf(out, n, "--:--"); return; }
    int s = ms / 1000;
    if (s >= 3600) snprintf(out, n, "%d:%02d:%02d", s / 3600, (s / 60) % 60, s % 60);
    else           snprintf(out, n, "%d:%02d", s / 60, s % 60);
}

/* --------------------------- folder scanning --------------------------- */
static int ent_cmp(const void *a, const void *b)
{
    const struct ent *x = a, *y = b;
    if (x->is_dir != y->is_dir) return y->is_dir - x->is_dir;   /* folders first */
    return strcasecmp(x->name, y->name);
}

static void gal_load(const char *dir)
{
    char requested[sizeof cur_dir];
    nent = 0;
    if (!dir || !*dir) return;
    /* Copy before touching cur_dir: callers may pass a pointer into ents[]
     * (or cur_dir itself), and the old code then built child paths from the
     * wrong string. A bad path made readdir() see the parent directory while
     * every stat() child failed. */
    snprintf(requested, sizeof requested, "%s", dir);
    struct stat dst;
    if (stat(requested, &dst) == 0 && !S_ISDIR(dst.st_mode)) {
        char *slash = strrchr(requested, '/');
        if (slash && slash != requested) *slash = 0;
    }
    snprintf(cur_dir, sizeof cur_dir, "%s", requested);
    DIR *d = opendir(cur_dir);
    if (!d) {
        fprintf(stderr, "gallery: cannot open %s\n", cur_dir);
        return;
    }
    struct dirent *e;
    int seen = 0, kept = 0;
    while ((e = readdir(d)) != NULL && nent < MAX_ENT) {
        if (e->d_name[0] == '.') continue;
        seen++;
        char p[300];
        snprintf(p, sizeof p, "%s/%s", cur_dir, e->d_name);
        struct stat st;
        if (stat(p, &st) != 0) {
            fprintf(stderr, "gallery: stat failed for %s\n", p);
            continue;
        }
        int isdir = S_ISDIR(st.st_mode);
        struct ent *t = &ents[nent++];
        snprintf(t->name, sizeof t->name, "%s", e->d_name);
        snprintf(t->path, sizeof t->path, "%s", p);
        t->is_dir = isdir;
        t->kind = isdir ? 0 : is_text(e->d_name) ? 1 : is_image(e->d_name) ? 2 : is_media(e->d_name) ? 3 : 4;
        t->size = (long)st.st_size;
        kept++;
    }
    closedir(d);
    fprintf(stderr, "gallery: %s seen=%d kept=%d\n", cur_dir, seen, kept);
    qsort(ents, nent, sizeof ents[0], ent_cmp);
}

static void show_info(const char *path);

/* ------------------------------ image viewer ------------------------------ */
#define IMG_W 1280
#define IMG_H 800
#define IMG_BYTES ((size_t)IMG_W * IMG_H * 4)

static void image_stop(void)
{
    if (image_pid > 0) { kill(image_pid, SIGTERM); waitpid(image_pid, NULL, WNOHANG); image_pid = 0; }
    if (image_fd >= 0) { close(image_fd); image_fd = -1; }
    image_fill = 0;
}

static void image_apply_zoom(void)
{
    if (!img_obj) return;
    int sw = IMG_W * image_zoom / 256;
    int sh = IMG_H * image_zoom / 256;
    lv_img_set_zoom(img_obj, image_zoom);
    lv_obj_set_pos(img_obj, (SCR_W - sw) / 2, (SCR_H - sh) / 2);
}

static void image_back_cb(lv_event_t *e)
{
    (void)e;
    image_stop();
    k_rev();
    k_nav(scr_gal);
}

static void image_click_cb(lv_event_t *e)
{
    (void)e;
    int64_t now = lv_tick_get();
    if (last_img_tap && now - last_img_tap < 350) {
        image_zoom = image_zoom >= 250 ? 128 : 512;
        image_apply_zoom();
        last_img_tap = 0;
    } else {
        last_img_tap = now;
    }
}

static int image_start(const char *path)
{
    image_stop();
    if (!img_buf) img_buf = malloc(IMG_BYTES);
    if (!img_buf) { ui_toast("图片内存不足"); return -1; }
    memset(img_buf, 0, IMG_BYTES);
    int fds[2];
    if (pipe(fds) < 0) return -1;
    pid_t p = fork();
    if (p == 0) {
        dup2(fds[1], STDOUT_FILENO);
        close(fds[0]); close(fds[1]);
        int lg = open("/tmp/storycam-image.log", O_WRONLY|O_CREAT|O_TRUNC, 0666);
        if (lg >= 0) { dup2(lg, STDERR_FILENO); close(lg); }
        execl(SC "/storycam-player.sh", "storycam-player.sh", "--file", path,
              "--width", "1280", "--height", "800", "--format", "BGRA", "--still", (char *)NULL);
        _exit(127);
    }
    close(fds[1]);
    if (p < 0) { close(fds[0]); return -1; }
    fcntl(fds[0], F_SETFL, O_NONBLOCK);
    image_fd = fds[0]; image_pid = p; image_fill = 0;
    if (img_status) { lv_obj_clear_flag(img_status, LV_OBJ_FLAG_HIDDEN); lv_label_set_text(img_status, "正在解码图片…"); }
    return 0;
}

static void image_tick(lv_timer_t *t)
{
    (void)t;
    if (!scr_image || lv_scr_act() != scr_image) return;
    if (image_fd >= 0) {
        ssize_t n = read(image_fd, img_buf + image_fill, IMG_BYTES - (size_t)image_fill);
        if (n > 0) image_fill += (int)n;
        if (image_fill == (int)IMG_BYTES) {
            img_dsc.header.always_zero = 0;
            img_dsc.header.cf = LV_IMG_CF_TRUE_COLOR;
            img_dsc.header.w = IMG_W;
            img_dsc.header.h = IMG_H;
            img_dsc.data_size = IMG_BYTES;
            img_dsc.data = img_buf;
            lv_img_set_src(img_obj, &img_dsc);
            image_zoom = 128;
            image_apply_zoom();
            if (img_status) lv_obj_add_flag(img_status, LV_OBJ_FLAG_HIDDEN);
            image_stop();
        } else if (n == 0) {
            if (image_fill == 0 && img_status) lv_label_set_text(img_status, "图片无法解码");
            image_stop();
        } else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
            image_stop();
            if (img_status) lv_label_set_text(img_status, "图片读取失败");
        }
    }
    int x1, y1, x2, y2;
    if (lvgl_port_touch_points(&x1, &y1, &x2, &y2) == 2) {
        int dx = x2 - x1, dy = y2 - y1;
        int dist = (int)sqrt((double)dx*dx + (double)dy*dy);
        if (pinch_last > 0 && dist > 0) {
            image_zoom = image_zoom * dist / pinch_last;
            if (image_zoom < 64) image_zoom = 64;
            if (image_zoom > 1024) image_zoom = 1024;
            image_apply_zoom();
        }
        pinch_last = dist;
    } else {
        pinch_last = 0;
    }
}

static void open_image_file(const char *path)
{
    k_nav(scr_image);
    if (image_start(path) < 0) { ui_toast("图片启动失败"); }
}

static void show_info(const char *path);

/* --------------------------- text viewer / open --------------------------- */
static lv_obj_t *open_modal_obj;
static char open_path[300];

static void text_back_cb(lv_event_t *e)
{
    (void)e;
    k_rev();
    k_nav(scr_gal);
}

static void open_text_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) { ui_toast("无法读取文件"); return; }
    size_t cap = 256 * 1024, n;
    char *buf = malloc(cap + 64);
    if (!buf) { fclose(f); ui_toast("内存不足"); return; }
    n = fread(buf, 1, cap, f);
    fclose(f);
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)buf[i];
        if (c == 0 || (c < 32 && c != '\n' && c != '\r' && c != '\t')) buf[i] = ' ';
    }
    buf[n] = 0;
    if (n == cap) strcat(buf, "\n\n…（文件较大，已截断）");
    const char *base = strrchr(path, '/');
    char title[80];
    snprintf(title, sizeof title, "%s", base ? base + 1 : path);
    lv_label_set_text(text_title, title);
    lv_label_set_text(text_body, buf);
    free(buf);
    k_nav(scr_text);
}

static void modal_close(void)
{
    if (open_modal_obj) { lv_obj_del(open_modal_obj); open_modal_obj = NULL; }
}

static void modal_choice_cb(lv_event_t *e)
{
    int choice = (int)(intptr_t)lv_event_get_user_data(e);
    char path[300];
    snprintf(path, sizeof path, "%s", open_path);
    modal_close();
    if (choice == 1) open_text_file(path);
    else if (choice == 2) open_image_file(path);
    else if (choice == 3) {
        if (is_media(path)) ui_gallery_play(path);
        else ui_toast("该文件不是视频或音频");
    } else if (choice == 4) show_info(path);
}

static void modal_cancel_cb(lv_event_t *e) { (void)e; modal_close(); }

static void open_modal(int i)
{
    if (i < 0 || i >= nent || ents[i].is_dir) return;
    modal_close();
    snprintf(open_path, sizeof open_path, "%s", ents[i].path);
    open_modal_obj = mk_box(lv_layer_top(), 0, 0, SCR_W, SCR_H, 0x000000, LV_OPA_70, 0);
    lv_obj_add_flag(open_modal_obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(open_modal_obj, modal_cancel_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *panel = mk_box(open_modal_obj, 0, 0, 520, 310, 0x14120F, LV_OPA_COVER, 0);
    lv_obj_center(panel);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_border_width(panel, 1, 0);
    lv_obj_set_style_border_color(panel, lv_color_hex(0xF2F0EC), 0);
    lv_obj_set_style_border_opa(panel, (lv_opa_t)26, 0);
    mk_label(panel, "打开方式", 24, C_TEXT, 24, 20);
    lv_obj_t *name = mk_label(panel, ents[i].name, 15, C_DIM, 24, 62);
    lv_obj_set_width(name, 472);
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
    int y = 108;
    mk_pill(panel, 24, y, 220, "文本打开", NULL);
    lv_obj_t *b = lv_obj_get_child(panel, lv_obj_get_child_cnt(panel) - 1);
    if (b) lv_obj_add_event_cb(b, modal_choice_cb, LV_EVENT_CLICKED, (void *)(intptr_t)1);
    mk_pill(panel, 276, y, 220, "图片打开", NULL);
    b = lv_obj_get_child(panel, lv_obj_get_child_cnt(panel) - 1);
    if (b) lv_obj_add_event_cb(b, modal_choice_cb, LV_EVENT_CLICKED, (void *)(intptr_t)2);
    mk_pill(panel, 24, y + 54, 220, "视频/音频", NULL);
    b = lv_obj_get_child(panel, lv_obj_get_child_cnt(panel) - 1);
    if (b) lv_obj_add_event_cb(b, modal_choice_cb, LV_EVENT_CLICKED, (void *)(intptr_t)3);
    mk_pill(panel, 276, y + 54, 220, "文件信息", NULL);
    b = lv_obj_get_child(panel, lv_obj_get_child_cnt(panel) - 1);
    if (b) lv_obj_add_event_cb(b, modal_choice_cb, LV_EVENT_CLICKED, (void *)(intptr_t)4);
    mk_pill(panel, 24, y + 108, 472, "取消", modal_cancel_cb);
}

/* ------------------------------ browser UI ------------------------------ */
static void open_text_file(const char *path);
static void open_modal(int i);
static void gal_row_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= nent) return;
    if (ents[i].is_dir) {
        gal_load(ents[i].path);
        ui_gallery_rebuild();
    } else {
        open_modal(i);
    }
}

void ui_gallery_rebuild(void)
{
    lv_obj_clean(gal_list);
    set_text(gal_path, cur_dir);
    if (nent == 0) {
        mk_label(gal_list, "（没有媒体文件）", 18, C_DIM, 8, 8);
        return;
    }
    for (int i = 0; i < nent; i++) {
        int y = i * ROW_H;
        lv_obj_t *r = mk_box(gal_list, 0, y, SCR_W - MARGIN * 2 - 6, ROW_H - 3,
                             C_BG, LV_OPA_TRANSP, 0);
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(r, gal_row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_set_style_bg_color(r, lv_color_hex(0xF2F0EC), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(r, (lv_opa_t)14, LV_STATE_PRESSED);
        lv_obj_set_style_radius(r, 0, LV_STATE_PRESSED);

        char nm[96];
        if (ents[i].is_dir) snprintf(nm, sizeof nm, "[ %s ]", ents[i].name);
        else                snprintf(nm, sizeof nm, "%s", ents[i].name);
        lv_obj_t *l = mk_label(r, nm, 17, ents[i].is_dir ? C_ACCENT : C_TEXT, 6, 9);
        lv_obj_set_width(l, 460);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);

        if (!ents[i].is_dir) {
            char meta[64], sz[24];
            const char *kind = ents[i].kind == 1 ? "文本" : ents[i].kind == 2 ? "图片" :
                               ents[i].kind == 3 ? (is_video(ents[i].name) ? "视频" : "音频") : "文件";
            human_size(ents[i].size, sz, sizeof sz);
            snprintf(meta, sizeof meta, "%s · %s", kind, sz);
            lv_obj_t *s = mk_label(r, meta, 14, C_DIM, 490, 12);
            lv_obj_set_width(s, 150);
            lv_obj_set_style_text_align(s, LV_TEXT_ALIGN_RIGHT, 0);
        }
        mk_box(gal_list, 6, y + ROW_H - 4, SCR_W - MARGIN * 2 - 18, 1,
               0xF2F0EC, (lv_opa_t)C_LINE, 0);
    }
}

static void show_info(const char *path);
static void video_stop(void);
static void start_player(const char *path, int video);

/* --------------------------- in-app video ---------------------------
 * DJI's patched xdg_toplevel rejects the resize every video sink sends, so a
 * handed-over player has sound but no picture.  Instead gst-launch renders the
 * video to raw BGRA frames on a pipe and we blit them into an LVGL image:
 * no Wayland protocol involved at all.  Pause is SIGSTOP on the pipeline. */
static void video_stop(void)
{
    if (vid_pid > 0) {
        kill(vid_pid, SIGCONT);
        kill(vid_pid, SIGTERM);
        int st;
        for (int i = 0; i < 20; i++) {
            if (waitpid(vid_pid, &st, WNOHANG) == vid_pid) { vid_pid = 0; break; }
            usleep(20000);
        }
        if (vid_pid > 0) { kill(vid_pid, SIGKILL); waitpid(vid_pid, &st, 0); vid_pid = 0; }
    }
    if (vid_fd >= 0) { close(vid_fd); vid_fd = -1; }
    vid_fill = 0;
    vid_paused = 0;
    if (vid_timer) lv_timer_pause(vid_timer);
}

static int video_start(const char *path)
{
    if (!vid_stage) vid_stage = malloc(FRAME_SZ);
    if (!vid_disp)  vid_disp  = malloc(FRAME_SZ);
    if (!vid_stage || !vid_disp) return -1;
    memset(vid_disp, 0, FRAME_SZ);
    /* the descriptor was built at init, before the buffer existed */
    vid_dsc.data = vid_disp;
    vid_dsc.data_size = FRAME_SZ;
    vid_dsc_alt.data = vid_disp;
    vid_dsc_alt.data_size = FRAME_SZ;

    int fds[2];
    if (pipe(fds) < 0) return -1;
    pid_t p = fork();
    if (p == 0) {
        dup2(fds[1], STDOUT_FILENO);
        close(fds[0]);
        close(fds[1]);
        int e = open("/tmp/media-video.log", O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (e >= 0) { dup2(e, STDERR_FILENO); close(e); }
        setenv("XDG_RUNTIME_DIR", "/run/user/root", 1);
        execl(SC "/storycam-player.sh", "storycam-player.sh",
              "--file", path, "--width", "712", "--height", "400",
              "--format", "BGRA", (char *)NULL);
        _exit(127);
    }
    close(fds[1]);
    if (p < 0) { close(fds[0]); return -1; }
    /* A frame is bigger than the default pipe, but the 25 ms pump drains it in
     * chunks; using F_SETPIPE_SZ is not portable to this old libc. */
    fcntl(fds[0], F_SETFL, O_NONBLOCK);
    vid_fd = fds[0];
    vid_pid = p;
    vid_fill = 0;
    vid_paused = 0;
    if (vid_timer) lv_timer_resume(vid_timer);
    return 0;
}

/* drain whatever the pipeline produced; publish only whole frames */
static void video_pump(void)
{
    if (vid_fd < 0) return;
    for (;;) {
        ssize_t n = read(vid_fd, vid_stage + vid_fill, FRAME_SZ - vid_fill);
        if (n > 0) {
            vid_fill += (size_t)n;
            if (vid_fill == FRAME_SZ) {
                memcpy(vid_disp, vid_stage, FRAME_SZ);
                vid_fill = 0;
                if (vid_img) {
                    /* LVGL keys its image cache on the src pointer, and
                     * lv_img_cache_invalidate_src() would free img_data — which
                     * for a TRUE_COLOR image is OUR buffer.  Alternate between
                     * two descriptors instead: the pointer change is what tells
                     * LVGL the picture is new. */
                    vid_toggle ^= 1;
                    lv_img_set_src(vid_img, vid_toggle ? &vid_dsc : &vid_dsc_alt);
                    lv_obj_invalidate(vid_img);
                }
            }
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
        if (n == 0) {                    /* pipeline finished */
            video_stop();
            if (vid_btn_pp) set_text(pill_text(vid_btn_pp), "播放");
            if (lv_scr_act() == scr_video) {
                ui_gallery_rebuild();
                k_rev();
                k_nav(scr_gal);
            }
            return;
        }
        return;
    }
}

static void vid_pp_cb(lv_event_t *e)
{
    (void)e;
    if (vid_pid <= 0) return;
    if (vid_paused) { kill(vid_pid, SIGCONT); vid_paused = 0; set_text(pill_text(vid_btn_pp), "暂停"); }
    else            { kill(vid_pid, SIGSTOP); vid_paused = 1; set_text(pill_text(vid_btn_pp), "继续"); }
}

static void vid_stop_cb(lv_event_t *e)
{
    (void)e;
    video_stop();
    ui_gallery_rebuild();
    k_rev();
    k_nav(scr_gal);
}

static void vid_info_cb(lv_event_t *e)
{
    (void)e;
    if (playing_path[0]) show_info(playing_path);
}

/* audio-only: stop the video pipe, restart the same file through the audio
 * backend (fakesink) so the sound keeps going with no picture */
static void vid_audio_cb(lv_event_t *e)
{
    (void)e;
    char path[400];
    snprintf(path, sizeof path, "%s", playing_path);
    if (!path[0]) return;
    video_stop();
    k_nav(scr_play);
    start_player(path, 0);
}

static void video_play(const char *path)
{
    snprintf(playing_path, sizeof playing_path, "%s", path);
    k_nav(scr_video);
    if (video_start(path) < 0) {
        ui_toast("视频启动失败");
        return;
    }
    if (vid_btn_pp) set_text(pill_text(vid_btn_pp), "暂停");
}

/* --------------------------- player plumbing --------------------------- */
static void media_cmd(const char *keys)
{
    FILE *f = fopen(MEDIA_CMD, "w");
    if (!f) return;
    fputs(keys, f);
    fclose(f);
}

static int media_running(void)
{
    FILE *f = fopen(MEDIA_PID, "r");
    if (!f) return 0;
    int pid = 0;
    if (fscanf(f, "%d", &pid) != 1) pid = 0;
    fclose(f);
    if (pid <= 0) return 0;
    char p[32];
    snprintf(p, sizeof p, "/proc/%d", pid);
    return access(p, F_OK) == 0;
}

static void media_stop(void)
{
    if (system("sh " MEDIA_SH " stop >/dev/null 2>&1") < 0) { /* ignore */ }
    playing = 0;
    playing_path[0] = 0;
}

static char *strrstr_(char *h, const char *n)
{
    char *last = NULL, *p = h;
    while ((p = strstr(p, n)) != NULL) { last = p; p++; }
    return last;
}

/* parse the tail of gst-play's stdout: "0:00:12.3 / 0:01:15.0 [已暂停]" */
static void media_progress(int *pos, int *dur, int *paused)
{
    *pos = *dur = -1;
    *paused = 0;
    FILE *f = fopen(MEDIA_OUT, "r");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    long back = sz > 8192 ? 8192 : sz;
    fseek(f, sz - back, SEEK_SET);
    static char buf[8300];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    buf[n] = 0;
    fclose(f);

    char *vlc = strrchr(buf, 'S');
    if (vlc && strncmp(vlc, "SC_VLC_POS ", 11) == 0) {
        long long pms = 0, dms = 0; int vp = 0;
        if (sscanf(vlc + 11, "%lld %lld %d", &pms, &dms, &vp) == 3) {
            *pos = (int)pms; *dur = (int)dms; *paused = vp;
            return;
        }
    }
    char *best = NULL, *p = buf;
    while ((p = strstr(p, " / ")) != NULL) { best = p; p++; }
    if (best) {
        char *ls = best;
        while (ls > buf && (isdigit((unsigned char)ls[-1]) || ls[-1] == ':' || ls[-1] == '.')) ls--;
        int h1, m1, s1, h2, m2, s2;
        float f1, f2;
        if (sscanf(ls, "%d:%d:%d.%f / %d:%d:%d.%f", &h1, &m1, &s1, &f1, &h2, &m2, &s2, &f2) == 8) {
            *pos = ((h1 * 60 + m1) * 60 + s1) * 1000 + (int)(f1 * 1000);
            *dur = ((h2 * 60 + m2) * 60 + s2) * 1000 + (int)(f2 * 1000);
        }
    }
    char *pz = strrstr_(buf, "已暂停");
    char *pl = strrstr_(buf, "播放中");
    if (pz && (!pl || pz > pl)) *paused = 1;
}

/* ------------------------------- lyrics ------------------------------- */
static void lrc_load(const char *media_path)
{
    nlrc = 0;
    lrc_idx = -1;
    char p[320];
    snprintf(p, sizeof p, "%s", media_path);
    char *dot = strrchr(p, '.');
    if (!dot) return;
    snprintf(dot, sizeof p - (size_t)(dot - p), ".lrc");
    FILE *f = fopen(p, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f) && nlrc < MAX_LRC) {
        int m, s, cs;
        char *txt = strchr(line, ']');
        if (line[0] != '[' || !txt) continue;
        if (sscanf(line, "[%d:%d.%d]", &m, &s, &cs) != 3) continue;
        txt++;
        while (*txt == ' ') txt++;
        size_t len = strlen(txt);
        while (len && (txt[len - 1] == '\n' || txt[len - 1] == '\r')) txt[--len] = 0;
        lrc[nlrc].ms = (m * 60 + s) * 1000 + cs * 10;
        snprintf(lrc[nlrc].text, sizeof lrc[nlrc].text, "%s", txt);
        nlrc++;
    }
    fclose(f);
}

static void lrc_update(int pos_ms)
{
    if (nlrc == 0) { set_text(play_lyric, ""); return; }
    int idx = -1;
    for (int i = 0; i < nlrc; i++)
        if (pos_ms >= lrc[i].ms) idx = i;
    if (idx == lrc_idx) return;
    lrc_idx = idx;
    set_text(play_lyric, idx >= 0 ? lrc[idx].text : "");
}

/* ------------------------------ info panel ------------------------------ */
static void info_close_cb(lv_event_t *e) { (void)e; if (info_modal) { lv_obj_del_async(info_modal); info_modal = NULL; } }

static void show_info(const char *path)
{
    char cmd[520];
    snprintf(cmd, sizeof cmd, "sh " MEDIA_SH " info '%s' 2>&1 | grep -E 'Duration|container|audio #|video #|Width|Height|Frame rate|Bitrate|Channels|Sample rate' | head -14", path);
    FILE *f = popen(cmd, "r");
    if (!f) return;
    static char txt[1200];
    size_t used = 0;
    txt[0] = 0;
    char line[160];
    while (fgets(line, sizeof line, f) && used < sizeof txt - 80) {
        size_t l = strlen(line);
        if (used + l >= sizeof txt - 1) break;
        memcpy(txt + used, line, l);
        used += l;
        txt[used] = 0;
    }
    pclose(f);

    info_modal = mk_box(lv_layer_top(), 0, 0, SCR_W, SCR_H, 0x000000, LV_OPA_70, 0);
    lv_obj_add_flag(info_modal, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(info_modal, info_close_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *panel = mk_box(info_modal, 0, 0, 600, 320, 0x14120F, LV_OPA_COVER, 0);
    lv_obj_center(panel);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_border_width(panel, 1, 0);
    lv_obj_set_style_border_color(panel, lv_color_hex(0xF2F0EC), 0);
    lv_obj_set_style_border_opa(panel, (lv_opa_t)26, 0);
    mk_label(panel, "视频信息", 20, C_TEXT, 20, 14);
    lv_obj_t *l = mk_label(panel, txt[0] ? txt : "（读取失败）", 14, 0xC9C5BF, 20, 50);
    lv_obj_set_width(l, 560);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    mk_pill(panel, 240, 268, 120, "关闭", info_close_cb);
}

/* ------------------------------ playback ------------------------------ */
static void play_ui_refresh(void);

static void start_player(const char *path, int video)
{
    media_stop();
    char cmd[560];
    snprintf(cmd, sizeof cmd, "sh " MEDIA_SH " start '%s' %s >/dev/null 2>&1",
             path, video ? "video" : "audio");
    if (system(cmd) < 0) return;
    playing = 1;
    playing_video = video;
    snprintf(playing_path, sizeof playing_path, "%s", path);

    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    set_text(play_title, base);
    lrc_load(path);
    lrc_idx = -2;                    /* force a lyric refresh */
    set_text(play_state, video ? "视频播放中" : "播放中");
    set_text(pill_text(play_btn_pp), "暂停");

    if (video) {
        /* hand the screen over: suspend our window, waylandsink draws on top */
        lvgl_port_suspend();
        suspended_for_video = 1;
    } else {
        suspended_for_video = 0;
    }
}

void ui_gallery_play(const char *path)
{
    /* Video cannot use a handed-over player: DJI's patched xdg_toplevel rejects
     * the resize every video sink sends, so that path gives sound and no
     * picture.  Draw the frames in-app instead (see video_play). */
    if (is_video(path)) {
        video_play(path);
        return;
    }
    k_nav(scr_play);
    start_player(path, 0);
}

/* ------------------------------ callbacks ------------------------------ */
static void gal_back_cb(lv_event_t *e)
{
    (void)e;
    /* 上一级；已经在最顶层就退出浏览器回首页。
     * ★ 别再用 strlen 阈值把 /mnt 强改成 "/" —— 那样会一路爬到根目录，
     *   再点一次返回整块 UI 就没了（实测能复现桌面直接退出）。 */
    char up[320];
    const char *slash = strrchr(cur_dir, '/');
    if (slash && slash != cur_dir) {
        snprintf(up, sizeof up, "%.*s", (int)(slash - cur_dir), cur_dir);
        if (up[0] == '\0' || strcmp(up, "/") == 0) {   /* 再往上就是根了：回首页 */
            k_rev();
            ui_show_home();
            return;
        }
        gal_load(up);
        ui_gallery_rebuild();
        return;
    }
    k_rev();
    ui_show_home();
}

static void play_back_cb(lv_event_t *e)
{
    (void)e;
    media_stop();
    if (suspended_for_video) { lvgl_port_resume(); suspended_for_video = 0; }
    ui_gallery_rebuild();
    k_rev();
    k_nav(scr_gal);
}

static void pp_cb(lv_event_t *e)
{
    (void)e;
    if (!playing) return;
    media_cmd(" ");
}

static void seek_back_cb(lv_event_t *e)  { (void)e; if (playing) media_cmd("\033[D"); }
static void seek_fwd_cb(lv_event_t *e)   { (void)e; if (playing) media_cmd("\033[C"); }

static void info_cb(lv_event_t *e)
{
    (void)e;
    if (playing_path[0]) show_info(playing_path);
}

static void audioonly_cb(lv_event_t *e)
{
    (void)e;
    if (!playing || playing_video) { ui_toast("仅音频播放时可用"); return; }
    logic_screen_off();              /* tap anywhere to wake it again */
    ui_toast("息屏播放中，点屏幕唤醒");
}

static void stop_cb(lv_event_t *e)
{
    (void)e;
    media_stop();
    set_text(play_state, "已停止");
    set_text(pill_text(play_btn_pp), "播放");
}

/* -------------------------------- tick -------------------------------- */
/* the interactive player stays alive after the playlist ends, so watch for the
 * end marker as well as for the process going away */
static int media_finished(void)
{
    FILE *f = fopen(MEDIA_OUT, "r");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    long back = sz > 4096 ? 4096 : sz;
    fseek(f, sz - back, SEEK_SET);
    static char buf[4200];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    buf[n] = 0;
    fclose(f);
    return strstr(buf, "播放列表已结束") != NULL || strstr(buf, "SC_VLC end") != NULL;
}

static void play_tick(lv_timer_t *t)
{
    (void)t;
    video_pump();
    if (suspended_for_video) {
        if (!media_running() || media_finished()) {   /* video over: take the screen back */
            media_stop();
            suspended_for_video = 0;
            lvgl_port_resume();
            playing = 0;
            set_text(play_state, "播放结束");
        }
        return;
    }
    if (!playing) return;
    if (!media_running() || media_finished()) {
        media_stop();
        set_text(play_state, "播放结束");
        set_text(pill_text(play_btn_pp), "播放");
        return;
    }
    int pos, dur, paused;
    media_progress(&pos, &dur, &paused);
    if (dur > 0) {
        lv_bar_set_range(play_bar, 0, dur);
        lv_bar_set_value(play_bar, pos < 0 ? 0 : pos, LV_ANIM_OFF);
    }
    char b[48];
    char t1[16], t2[16];
    fmt_time(pos, t1, sizeof t1);
    fmt_time(dur, t2, sizeof t2);
    snprintf(b, sizeof b, "%s / %s", t1, t2);
    set_text(play_time, b);
    set_text(play_state, paused ? "已暂停" : "播放中");
    set_text(pill_text(play_btn_pp), paused ? "播放" : "暂停");
    lrc_update(pos);
}

static void video_tick(lv_timer_t *t)
{
    (void)t;
    video_pump();
}

/* -------------------------------- build -------------------------------- */
/* header 走 kit 的 k_screen（返回、大标题、分隔线跟其它页同一套），
 * 原来路径/曲名塞在标题正下方，行盒一叠就把字切在分隔线上了 */
static lv_obj_t *mk_screen(const char *title, lv_event_cb_t back)
{
    return k_screen(title, back, NULL, NULL, NULL);
}

static lv_obj_t *mk_list(lv_obj_t *s, int y)
{
    lv_obj_t *l = lv_obj_create(s);
    lv_obj_set_pos(l, MARGIN, y);
    lv_obj_set_size(l, SCR_W - MARGIN * 2, SCR_H - y - 8);
    lv_obj_set_style_bg_opa(l, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(l, 0, 0);
    lv_obj_set_style_radius(l, 0, 0);
    lv_obj_set_style_pad_all(l, 0, 0);
    lv_obj_set_scroll_dir(l, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(l, LV_SCROLLBAR_MODE_AUTO);
    return l;
}

void ui_gallery_init(void)
{
    /* browser */
    scr_gal = mk_screen("文件管理", gal_back_cb);
    /* 当前路径放 header 右侧（垂直居中 + 超长打点），不再跟标题叠在一起 */
    gal_path = mk_label(scr_gal, cur_dir, 14, 0x6B655C, 320,
                        (K_HEAD_H - lv_font_get_line_height(ui_font(14))) / 2);
    lv_obj_set_width(gal_path, K_W - K_PAD - 320);
    lv_label_set_long_mode(gal_path, LV_LABEL_LONG_DOT);
    gal_list = mk_list(scr_gal, TOP_H + 14);

    /* text viewer */
    scr_text = mk_screen("文本", text_back_cb);
    text_title = mk_label(scr_text, "-", 17, C_TEXT, 320,
                          (K_HEAD_H - lv_font_get_line_height(ui_font(17))) / 2);
    lv_obj_set_width(text_title, K_W - K_PAD - 320);
    lv_label_set_long_mode(text_title, LV_LABEL_LONG_DOT);
    lv_obj_t *tv = lv_obj_create(scr_text);
    lv_obj_set_pos(tv, MARGIN, TOP_H + 14);
    lv_obj_set_size(tv, SCR_W - MARGIN * 2, SCR_H - TOP_H - 24);
    lv_obj_set_style_bg_color(tv, lv_color_hex(0x14120F), 0);
    lv_obj_set_style_bg_opa(tv, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(tv, 1, 0);
    lv_obj_set_style_border_color(tv, lv_color_hex(0x232019), 0);
    lv_obj_set_style_radius(tv, 0, 0);
    lv_obj_set_style_pad_all(tv, 10, 0);
    lv_obj_set_scroll_dir(tv, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(tv, LV_SCROLLBAR_MODE_AUTO);
    text_body = lv_label_create(tv);
    lv_obj_set_width(text_body, SCR_W - MARGIN * 2 - 24);
    lv_label_set_long_mode(text_body, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(text_body, ui_font(17), 0);
    lv_obj_set_style_text_color(text_body, lv_color_hex(0xE8E4DC), 0);
    lv_label_set_text(text_body, "");

    /* image viewer */
    scr_image = mk_screen("图片", image_back_cb);
    img_obj = lv_img_create(scr_image);
    lv_obj_set_pos(img_obj, 0, 0);
    lv_obj_add_flag(img_obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(img_obj, image_click_cb, LV_EVENT_CLICKED, NULL);
    img_status = mk_label(scr_image, "正在解码图片…", 18, C_DIM, MARGIN, 120);
    lv_timer_create(image_tick, 25, NULL);

    /* player */
    scr_play = mk_screen("播放", play_back_cb);
    play_title = mk_label(scr_play, "-", 20, C_TEXT, 320,
                          (K_HEAD_H - lv_font_get_line_height(ui_font(20))) / 2);
    lv_obj_set_width(play_title, K_W - K_PAD - 320);
    lv_label_set_long_mode(play_title, LV_LABEL_LONG_DOT);

    play_state = mk_label(scr_play, "未播放", 16, C_DIM, MARGIN, 96);
    play_bar = lv_bar_create(scr_play);
    lv_obj_set_pos(play_bar, MARGIN, 132);
    lv_obj_set_size(play_bar, SCR_W - MARGIN * 2, 10);
    lv_bar_set_range(play_bar, 0, 1000);
    lv_obj_set_style_bg_color(play_bar, lv_color_hex(0x232019), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(play_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(play_bar, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(play_bar, lv_color_hex(C_ACCENT), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(play_bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(play_bar, 0, LV_PART_INDICATOR);

    play_time = mk_label(scr_play, "--:-- / --:--", 16, C_DIM, MARGIN, 150);

    int bx = MARGIN, by = 186, bw = 96, bg = 8;
    play_btn_pp = mk_pill(scr_play, bx, by, bw, "暂停", pp_cb);           bx += bw + bg;
    mk_pill(scr_play, bx, by, bw, "-10 秒", seek_back_cb);               bx += bw + bg;
    mk_pill(scr_play, bx, by, bw, "+10 秒", seek_fwd_cb);                bx += bw + bg;
    mk_pill(scr_play, bx, by, bw, "信息", info_cb);                      bx += bw + bg;
    mk_pill(scr_play, bx, by, bw, "息屏播放", audioonly_cb);             bx += bw + bg;
    mk_pill(scr_play, bx, by, bw, "停止", stop_cb);

    play_lyric = mk_label(scr_play, "", 20, 0xCFCBC4, MARGIN, 250);
    lv_obj_set_width(play_lyric, SCR_W - MARGIN * 2);
    lv_obj_set_style_text_align(play_lyric, LV_TEXT_ALIGN_CENTER, 0);

    mk_label(scr_play, "歌词（同名 .lrc）", 13, 0x6B655C, MARGIN, 300);

    /* video screen: the frames fill the panel, controls float on top */
    scr_video = mk_screen("视频", vid_stop_cb);
    vid_dsc.header.always_zero = 0;
    vid_dsc.header.cf = LV_IMG_CF_TRUE_COLOR;
    vid_dsc.header.w = VID_W;
    vid_dsc.header.h = VID_H;
    vid_dsc.data_size = FRAME_SZ;
    vid_dsc.data = vid_disp;
    vid_dsc_alt = vid_dsc;               /* same buffer, different src pointer */
    vid_img = lv_img_create(scr_video);
    lv_img_set_src(vid_img, &vid_dsc);
    lv_obj_set_pos(vid_img, 0, 0);

    lv_obj_t *bar = mk_box(scr_video, 0, SCR_H - 56, SCR_W, 56, 0x000000, (lv_opa_t)170, 0);
    lv_obj_add_flag(bar, LV_OBJ_FLAG_CLICKABLE);
    vid_btn_pp = mk_pill(bar, 12, 10, 96, "暂停", vid_pp_cb);
    mk_pill(bar, 120, 10, 96, "停止", vid_stop_cb);
    mk_pill(bar, 228, 10, 96, "信息", vid_info_cb);
    /* audio-only: drop the picture and keep the sound playing */
    mk_pill(bar, 336, 10, 120, "仅音频", vid_audio_cb);

    poll = lv_timer_create(play_tick, 500, NULL);
    /* the video pipe needs draining far more often than the 500 ms UI poll, but
     * it must not wake the CPU when nothing is playing */
    vid_timer = lv_timer_create(video_tick, 25, NULL);
    lv_timer_pause(vid_timer);
}

void ui_show_gallery(void)
{
    /* Optional start directory: lets a script (or a test) point the browser at
     * a folder without walking the tree by hand. */
    FILE *f = fopen("/tmp/gallery-dir", "r");
    if (f) {
        char d[300] = {0};
        if (fgets(d, sizeof d, f)) {
            d[strcspn(d, "\r\n")] = 0;
            if (d[0] == '/') snprintf(cur_dir, sizeof cur_dir, "%s", d);
        }
        fclose(f);
    } else if (access(cur_dir, R_OK) != 0) {
        const char *fallbacks[] = { "/mnt/media_rw/sd/DCIM", "/mnt/media_rw/emulated/DCIM",
                                    "/mnt/media_rw/sd", "/mnt/media_rw/emulated", "/mnt/media_rw" };
        for (size_t i = 0; i < sizeof fallbacks / sizeof fallbacks[0]; i++)
            if (access(fallbacks[i], R_OK) == 0) { snprintf(cur_dir, sizeof cur_dir, "%s", fallbacks[i]); break; }
    }
    gal_load(cur_dir);
    ui_gallery_rebuild();
    k_nav(scr_gal);
}
