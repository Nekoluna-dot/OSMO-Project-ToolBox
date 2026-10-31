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
#define TOP_H   58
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
    long size;
};

struct lrc { int ms; char text[96]; };

static lv_obj_t *scr_gal, *scr_play, *scr_video;
static lv_obj_t *gal_list, *gal_path;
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
static char cur_dir[300] = "/mnt";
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

static int is_media(const char *name)
{
    static const char *const EXT[] = { ".mp4", ".mov", ".mkv", ".avi", ".m4v", ".webm",
                                       ".mp3", ".flac", ".wav", ".m4a", ".aac", ".ogg", ".opus" };
    return has_ext(name, EXT, sizeof EXT / sizeof EXT[0]);
}

static int is_video(const char *name)
{
    static const char *const EXT[] = { ".mp4", ".mov", ".mkv", ".avi", ".m4v", ".webm" };
    return has_ext(name, EXT, sizeof EXT / sizeof EXT[0]);
}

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
    nent = 0;
    if (dir != cur_dir) snprintf(cur_dir, sizeof cur_dir, "%s", dir);   /* snprintf with
                                        overlapping src/dst is undefined: never self-copy */
    DIR *d = opendir(cur_dir);
    if (!d) {
        fprintf(stderr, "gallery: cannot open %s\n", dir);
        return;
    }
    struct dirent *e;
    int seen = 0, kept = 0;
    while ((e = readdir(d)) != NULL && nent < MAX_ENT) {
        if (e->d_name[0] == '.') continue;
        seen++;
        char p[300];
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(p, &st) != 0) {
            fprintf(stderr, "gallery: stat failed for %s\n", p);
            continue;
        }
        int isdir = S_ISDIR(st.st_mode);
        if (!isdir && !is_media(e->d_name)) continue;
        struct ent *t = &ents[nent++];
        snprintf(t->name, sizeof t->name, "%s", e->d_name);
        snprintf(t->path, sizeof t->path, "%s", p);
        t->is_dir = isdir;
        t->size = (long)st.st_size;
        kept++;
    }
    closedir(d);
    fprintf(stderr, "gallery: %s seen=%d kept=%d\n", dir, seen, kept);
    qsort(ents, nent, sizeof ents[0], ent_cmp);
}

/* ------------------------------ browser UI ------------------------------ */
static void gal_row_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= nent) return;
    if (ents[i].is_dir) {
        gal_load(ents[i].path);
        ui_gallery_rebuild();
    } else {
        ui_gallery_play(ents[i].path);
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
            char sz[24];
            human_size(ents[i].size, sz, sizeof sz);
            lv_obj_t *s = mk_label(r, sz, 14, C_DIM, 490, 12);
            lv_obj_set_width(s, 130);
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
        /* add-borders keeps the aspect ratio: the frame is always 712x400 */
        execl("/bin/sh", "sh", "-c",
              "gst-launch-1.0 -q playbin uri=\"file://$1\" "
              "video-sink=\"videoscale add-borders=true ! videoconvert ! "
              "video/x-raw,format=BGRA,width=712,height=400 ! fdsink fd=1 sync=true\" "
              "audio-sink=pulsesink", "sh", path, (char *)NULL);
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
                lv_scr_load_anim(scr_gal, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 240, 0, false);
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
    lv_scr_load_anim(scr_gal, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 240, 0, false);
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
    lv_scr_load_anim(scr_play, LV_SCR_LOAD_ANIM_FADE_IN, 240, 0, false);
    start_player(path, 0);
}

static void video_play(const char *path)
{
    snprintf(playing_path, sizeof playing_path, "%s", path);
    lv_scr_load_anim(scr_video, LV_SCR_LOAD_ANIM_MOVE_LEFT, 240, 0, false);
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
    lv_scr_load_anim(scr_play, LV_SCR_LOAD_ANIM_MOVE_LEFT, 240, 0, false);
    start_player(path, 0);
}

/* ------------------------------ callbacks ------------------------------ */
static void gal_back_cb(lv_event_t *e)
{
    (void)e;
    /* one level up; at the top of the tree leave the browser and go home */
    char up[320];
    const char *slash = strrchr(cur_dir, '/');
    if (slash && slash != cur_dir) {
        snprintf(up, sizeof up, "%.*s", (int)(slash - cur_dir), cur_dir);
        if (strlen(up) < 6) snprintf(up, sizeof up, "/");
        gal_load(up);
        ui_gallery_rebuild();
        return;
    }
    ui_show_home();
}

static void play_back_cb(lv_event_t *e)
{
    (void)e;
    media_stop();
    if (suspended_for_video) { lvgl_port_resume(); suspended_for_video = 0; }
    ui_gallery_rebuild();
    lv_scr_load_anim(scr_gal, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 240, 0, false);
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
    return strstr(buf, "播放列表已结束") != NULL;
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
static lv_obj_t *mk_screen(const char *title, lv_event_cb_t back)
{
    lv_obj_t *s = lv_obj_create(NULL);
    lv_obj_remove_style_all(s);
    lv_obj_set_style_bg_color(s, lv_color_hex(C_BG), 0);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
    mk_pill(s, MARGIN, 12, 92, "< 返回", back);
    mk_label(s, title, 24, C_TEXT, MARGIN + 106, 16);
    return s;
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
    gal_path = mk_label(scr_gal, cur_dir, 14, 0x6B655C, MARGIN + 106, 44);
    lv_obj_set_width(gal_path, SCR_W - MARGIN * 2 - 110);
    lv_label_set_long_mode(gal_path, LV_LABEL_LONG_DOT);
    gal_list = mk_list(scr_gal, TOP_H + 12);

    /* player */
    scr_play = mk_screen("播放", play_back_cb);
    play_title = mk_label(scr_play, "-", 20, C_TEXT, MARGIN + 106, 44);
    lv_obj_set_width(play_title, SCR_W - MARGIN * 2 - 110);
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
    }
    gal_load(cur_dir);
    ui_gallery_rebuild();
    lv_scr_load_anim(scr_gal, LV_SCR_LOAD_ANIM_MOVE_LEFT, 240, 0, false);
}
