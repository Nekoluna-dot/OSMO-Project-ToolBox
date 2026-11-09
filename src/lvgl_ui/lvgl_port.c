/* Platform adapter: Wayland presentation and evdev input, no app actions. */
#define _GNU_SOURCE
#include "lvgl_port.h"
#include "touch_state.h"
#include "lvgl.h"
#include "xdg_shell_min.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define WIDTH 712
#define HEIGHT 400
#define PIXELS (WIDTH * HEIGHT)
#define BYTES ((size_t)PIXELS * 4)

static struct wl_display *dsp;
static struct wl_compositor *comp;
static struct wl_shm *shm;
static struct xdg_wm_base *wm;
static struct wl_output *out;
static struct wl_surface *surf;
static struct xdg_surface *xsurf;
static struct xdg_toplevel *top;
static char win_title[64];
static int configured, dead, suspended, pending, menu_paused, tfd = -1;
static int64_t last_touch_ms;           /* for the auto screen-off idle timer */
static struct { struct wl_buffer *buf; void *map; int busy; } frames[3];
static lv_color_t *pixels;      /* LVGL draw buffer: holds one dirty area, packed */
static lv_color_t *shadow;      /* full frame: dirty areas accumulated in place */
static lv_area_t dirty;         /* union of the areas flushed since the last present */
static int dirty_valid;
static volatile uint32_t frame_count;   /* 已上屏的整帧数：调试浮层据此算实际 FPS */
static lv_disp_draw_buf_t draw_buf;
static lv_disp_drv_t disp_drv;
static lv_indev_drv_t indev_drv;
static lv_indev_t *indev;
static struct touch_state touch;
static struct touch_sample current;

uint32_t lvgl_port_millis(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static void flush_wire(void)
{
    if (wl_display_flush(dsp) < 0 && errno != EAGAIN) dead = 1;
}

/* LVGL hands us the dirty area packed at the start of its draw buffer (stride =
 * area width); keep the frame in `shadow` at absolute coordinates, then copy
 * only the dirty rectangle into the compositor buffer. */
static void blit_packed(lv_color_t *dst, const lv_color_t *src, const lv_area_t *a)
{
    int aw = a->x2 - a->x1 + 1;
    int h = a->y2 - a->y1 + 1;
    for (int r = 0; r < h; r++)
        memcpy(dst + (size_t)(a->y1 + r) * WIDTH + a->x1,
               src + (size_t)r * aw,
               (size_t)aw * sizeof(lv_color_t));
}

static void present(void)
{
    if (!pending || !configured || dead || suspended || !dirty_valid) return;
    for (int i = 0; i < 3; i++) {
        if (frames[i].busy) continue;
        /* Hand over a *complete* frame (1.1 MB memcpy ≈ 0.1 ms): with the
         * 3-buffer rotation the undamaged region of the buffer we hand to the
         * compositor must still match what is on screen, and damage is then
         * only a hint that keeps weston's repaint small. */
        memcpy(frames[i].map, shadow, BYTES);
        frames[i].busy = 1;
        pending = 0;
        wl_surface_attach(surf, frames[i].buf, 0, 0);
        wl_surface_damage(surf, dirty.x1, dirty.y1,
                          dirty.x2 - dirty.x1 + 1, dirty.y2 - dirty.y1 + 1);
        wl_surface_commit(surf);
        flush_wire();
        dirty_valid = 0;
        return;
    }
    /* All buffers busy: keep the dirty rect in `shadow` and retry next loop. */
}

static void buffer_release(void *data, struct wl_buffer *buf)
{
    (void)buf;
    *(int *)data = 0;
}
static const struct wl_buffer_listener buffer_l = {buffer_release};
static void wm_ping(void *d, struct xdg_wm_base *m, uint32_t s)
{ (void)d; xdg_wm_base_pong(m, s); }
static const struct xdg_wm_base_listener wm_l = {wm_ping};
static void top_cfg(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *s)
{ (void)d; (void)t; (void)w; (void)h; (void)s; }
static void top_close(void *d, struct xdg_toplevel *t)
{ (void)d; (void)t; dead = 1; }
static const struct xdg_toplevel_listener top_l = {top_cfg, top_close, NULL, NULL};
static void xs_cfg(void *d, struct xdg_surface *xs, uint32_t serial)
{ (void)d; xdg_surface_ack_configure(xs, serial); configured = 1; }
static const struct xdg_surface_listener xs_l = {xs_cfg};
static void reg_g(void *d, struct wl_registry *r, uint32_t n, const char *iface, uint32_t v)
{
    (void)d;
    if (!strcmp(iface, "wl_compositor")) comp = wl_registry_bind(r, n, &wl_compositor_interface, v > 4 ? 4 : v);
    else if (!strcmp(iface, "wl_shm")) shm = wl_registry_bind(r, n, &wl_shm_interface, 1);
    else if (!strcmp(iface, "xdg_wm_base")) wm = wl_registry_bind(r, n, &xdg_wm_base_interface, 1);
    else if (!strcmp(iface, "wl_output") && !out) out = wl_registry_bind(r, n, &wl_output_interface, 1);
}
static void reg_rm(void *d, struct wl_registry *r, uint32_t n)
{ (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_l = {reg_g, reg_rm};

static int grab_touch(void)
{
    char path[64], name[256];
    const char *forced = getenv("LVGL_TOUCH_DEV");
    if (forced && *forced) {
        int fd = open(forced, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd >= 0 && ioctl(fd, EVIOCGRAB, 1) == 0) {
            tfd = fd;
            touch_state_reset(&touch);
            memset(&current, 0, sizeof current);
            fprintf(stderr, "lvgl: touch forced %s\n", forced);
            return 0;
        }
        if (fd >= 0) close(fd);
    }
    for (int i = 0; i < 64; i++) {
        snprintf(path, sizeof path, "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        if (ioctl(fd, EVIOCGNAME(sizeof name), name) >= 0) {
            /* The rear panel's driver name has changed across boots:
             * "fts_ts_3269" on the old firmware, "cyttsp5_mt" on this one.
             * Match its 400x712 ABS range first; keep the old name as a
             * fallback.  The front panel (fts_ts, 342x342) must not match. */
            struct input_absinfo ax, ay;
            int ranged = ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &ax) == 0 &&
                         ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &ay) == 0 &&
                         ax.maximum >= 350 && ax.maximum <= 450 &&
                         ay.maximum >= 650 && ay.maximum <= 800;
            int named = !strcmp(name, "fts_ts_3269") || !strcmp(name, "cyttsp5_mt");
            if (named || ranged) {
                if (ioctl(fd, EVIOCGRAB, 1) < 0) {
                    fprintf(stderr, "lvgl: cannot grab %s (%s): %s\n", path, name, strerror(errno));
                    close(fd);
                    return -1;
                }
                tfd = fd;
                touch_state_reset(&touch);
                memset(&current, 0, sizeof current);
                fprintf(stderr, "lvgl: touch acquired %s (%s)\n", path, name);
                return 0;
            }
        }
        close(fd);
    }
    fprintf(stderr, "lvgl: rear touch device not found\n");
    return -1;
}

static void flush_cb(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *color)
{
    if (!shadow || !color || area->x2 < area->x1 || area->y2 < area->y1) {
        lv_disp_flush_ready(drv);
        return;
    }
    lv_area_t a = *area;
    if (a.x1 < 0) a.x1 = 0;
    if (a.y1 < 0) a.y1 = 0;
    if (a.x2 > WIDTH - 1) a.x2 = WIDTH - 1;
    if (a.y2 > HEIGHT - 1) a.y2 = HEIGHT - 1;
    blit_packed(shadow, color, &a);

    if (!dirty_valid) { dirty = a; dirty_valid = 1; }
    else {
        if (a.x1 < dirty.x1) dirty.x1 = a.x1;
        if (a.y1 < dirty.y1) dirty.y1 = a.y1;
        if (a.x2 > dirty.x2) dirty.x2 = a.x2;
        if (a.y2 > dirty.y2) dirty.y2 = a.y2;
    }
    if (lv_disp_flush_is_last(drv)) {
        pending = 1;
        present();
        frame_count++;
    }
    lv_disp_flush_ready(drv);
}

static void indev_read_cb(lv_indev_drv_t *drv, lv_indev_data_t *data)
{
    (void)drv;
    if (access("/tmp/storycam-screen-locked", F_OK) == 0) {
        touch_state_reset(&touch);
        memset(&current, 0, sizeof current);
        data->state = LV_INDEV_STATE_RELEASED;
        data->continue_reading = false;
        return;
    }
    touch_state_pop(&touch, &current);
    data->point.x = current.x;
    data->point.y = current.y;
    data->state = current.down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    data->continue_reading = touch.count != 0;
}

/* The window is created at startup and again on every resume: see
 * lvgl_port_suspend() for why it is destroyed rather than just unmapped. */
static void window_create(void)
{
    surf = wl_compositor_create_surface(comp);
    xsurf = xdg_wm_base_get_xdg_surface(wm, surf);
    xdg_surface_add_listener(xsurf, &xs_l, NULL);
    top = xdg_surface_get_toplevel(xsurf);
    xdg_toplevel_add_listener(top, &top_l, NULL);
    xdg_toplevel_set_title(top, win_title);
    xdg_toplevel_set_app_id(top, win_title);
    xdg_toplevel_set_fullscreen(top, out);
    wl_surface_commit(surf);
    configured = 0;
    /* the compositor dropped every buffer with the old surface */
    for (int i = 0; i < 3; i++) frames[i].busy = 0;
}

static void window_destroy(void)
{
    if (top)   { xdg_toplevel_destroy(top);   top = NULL; }
    if (xsurf) { xdg_surface_destroy(xsurf);  xsurf = NULL; }
    if (surf)  { wl_surface_destroy(surf);    surf = NULL; }
    configured = 0;
    flush_wire();
}

int lvgl_port_init(const char *title)
{
    dsp = wl_display_connect(NULL);
    if (!dsp) return -1;
    fcntl(wl_display_get_fd(dsp), F_SETFD, FD_CLOEXEC);
    struct wl_registry *reg = wl_display_get_registry(dsp);
    wl_registry_add_listener(reg, &reg_l, NULL);
    if (wl_display_roundtrip(dsp) < 0 || !comp || !shm || !wm || !out) return -1;
    snprintf(win_title, sizeof win_title, "%s", title);
    pixels = calloc(PIXELS, sizeof *pixels);
    if (!pixels) return -1;
    shadow = calloc(PIXELS, sizeof *shadow);
    if (!shadow) return -1;
    for (int i = 0; i < 3; i++) {
        int fd = memfd_create("lvgl-frame", MFD_CLOEXEC);
        if (fd < 0) return -1;
        if (ftruncate(fd, BYTES) < 0) { close(fd); return -1; }
        frames[i].map = mmap(NULL, BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (frames[i].map == MAP_FAILED) { close(fd); return -1; }
        struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, BYTES);
        frames[i].buf = wl_shm_pool_create_buffer(pool, 0, WIDTH, HEIGHT, WIDTH * 4, WL_SHM_FORMAT_XRGB8888);
        wl_buffer_add_listener(frames[i].buf, &buffer_l, &frames[i].busy);
        wl_shm_pool_destroy(pool);
        close(fd);
    }
    xdg_wm_base_add_listener(wm, &wm_l, NULL);
    window_create();
    if (wl_display_roundtrip(dsp) < 0) return -1;
    lv_init();
    lv_disp_draw_buf_init(&draw_buf, pixels, NULL, PIXELS);
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = WIDTH;
    disp_drv.ver_res = HEIGHT;
    disp_drv.flush_cb = flush_cb;
    disp_drv.draw_buf = &draw_buf;
    lv_disp_drv_register(&disp_drv);
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = indev_read_cb;
    indev = lv_indev_drv_register(&indev_drv);
    last_touch_ms = (int64_t)lvgl_port_millis();   /* start the idle timer now */
    return grab_touch();
}

void lvgl_port_suspend(void)
{
    suspended = 1;
    lv_indev_enable(indev, false);
    lv_indev_reset(indev, NULL);
    if (tfd >= 0) { ioctl(tfd, EVIOCGRAB, 0); close(tfd); tfd = -1; }
    touch_state_reset(&touch);
    memset(&current, 0, sizeof current);
    /* Tear the window down instead of merely attaching a NULL buffer.
     * Measured on the device: with the desktop process still alive but its
     * fullscreen surface unmapped, the browser session that starts next never
     * becomes visible (black screen, Chrome itself is running and has attached
     * a buffer).  The same session displays fine once the desktop client is
     * gone — so the stale fullscreen toplevel is what keeps weston from showing
     * the browser.  Destroying it makes the hand-off identical to that case. */
    window_destroy();
    fprintf(stderr, "lvgl: window destroyed (suspended)\n");
}

int lvgl_port_is_suspended(void) { return suspended; }

void lvgl_port_menu_input(int pause)
{
    if (suspended) return;
    if (pause && !menu_paused) {
        if (tfd >= 0) { ioctl(tfd, EVIOCGRAB, 0); close(tfd); tfd = -1; }
        lv_indev_enable(indev, false);
        menu_paused = 1;
    } else if (!pause && menu_paused && grab_touch() == 0) {
        lv_indev_reset(indev, NULL);
        lv_indev_enable(indev, true);
        last_touch_ms = (int64_t)lvgl_port_millis();
        menu_paused = 0;
    }
}

int lvgl_port_resume(void)
{
    if (dead) return -1;
    if (grab_touch() < 0) {
        fprintf(stderr, "lvgl: resume deferred, touch device busy\n");
        return -1;
    }
    suspended = 0;
    lv_indev_enable(indev, true);
    last_touch_ms = (int64_t)lvgl_port_millis();
    window_create();
    /* Deliberately no wl_display_roundtrip() here: it would block the whole
     * desktop if the compositor stopped answering (observed as a frozen screen
     * after leaving the browser).  The configure arrives through the normal
     * event loop and present() only runs once `configured` is set. */
    flush_wire();
    /* the new surface has no content yet: force one full-screen paint */
    dirty_valid = 0;
    pending = 0;
    lv_obj_invalidate(lv_scr_act());
    fprintf(stderr, "lvgl: resumed (configured=%d)\n", configured);
    return 0;
}

void lvgl_port_close(void)
{
    if (tfd >= 0) { ioctl(tfd, EVIOCGRAB, 0); close(tfd); tfd = -1; }
    if (dsp) { wl_display_disconnect(dsp); dsp = NULL; }
    for (int i = 0; i < 3; i++)
        if (frames[i].map && frames[i].map != MAP_FAILED) munmap(frames[i].map, BYTES);
    free(pixels);
    free(shadow);
    pixels = NULL;
    shadow = NULL;
}

int lvgl_port_alive(void) { return !dead; }

/* ms since the last touch event (used by the auto screen-off timer) */
int64_t lvgl_port_idle_ms(void) { return (int64_t)lvgl_port_millis() - last_touch_ms; }

/* Sleep up to `ms`, but return immediately when there is input to read or a
 * compositor event.  This is what keeps the idle loop from waking 60+ times a
 * second just to find nothing to do. */
int lvgl_port_wait(uint32_t ms)
{
    struct pollfd p[2];
    int n = 0;
    if (tfd >= 0 && !suspended) {
        p[n].fd = tfd; p[n].events = POLLIN; p[n].revents = 0; n++;
    }
    if (dsp) {
        p[n].fd = wl_display_get_fd(dsp); p[n].events = POLLIN; p[n].revents = 0; n++;
    }
    if (n == 0) {
        usleep(ms * 1000);
        return 0;
    }
    return poll(p, (nfds_t)n, (int)ms) > 0 ? 1 : 0;
}

/* Ignore the current press until the finger lifts: used when a tap only wakes
 * the screen, so it must not also activate whatever is under it. */
int lvgl_port_touch_points(int *x1, int *y1, int *x2, int *y2)
{
    if (!current.down) return 0;
    *x1 = current.x; *y1 = current.y;
    if (!touch.down2) return 1;
    *x2 = touch.ry2; if (*x2 < 0) *x2 = 0; if (*x2 > 711) *x2 = 711;
    *y2 = 399 - touch.rx2; if (*y2 < 0) *y2 = 0; if (*y2 > 399) *y2 = 399;
    return 2;
}

void lvgl_port_swallow_touch(void)
{
    if (indev) lv_indev_wait_release(indev);
}

/* Write the current frame as a 24-bit BMP.  The shadow buffer holds the whole
 * screen in XRGB8888 (little endian: B,G,R,X) which is already BMP byte order,
 * so this is a row-reversed copy with the X byte dropped. */
int lvgl_port_snapshot(const char *path)
{
    if (!shadow) return -1;
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    const int src_row = WIDTH * 4;
    const int dst_row = WIDTH * 3;
    uint32_t filesize = 54 + (uint32_t)dst_row * HEIGHT;
    uint8_t hdr[54];
    memset(hdr, 0, sizeof hdr);
    hdr[0] = 'B'; hdr[1] = 'M';
    uint32_t v32;
    uint16_t v16;
    v32 = filesize;   memcpy(hdr + 2, &v32, 4);
    v32 = 54;         memcpy(hdr + 10, &v32, 4);
    v32 = 40;         memcpy(hdr + 14, &v32, 4);
    v32 = WIDTH;      memcpy(hdr + 18, &v32, 4);
    v32 = HEIGHT;     memcpy(hdr + 22, &v32, 4);
    v16 = 1;          memcpy(hdr + 26, &v16, 2);
    v16 = 24;         memcpy(hdr + 28, &v16, 2);
    v32 = (uint32_t)dst_row * HEIGHT; memcpy(hdr + 34, &v32, 4);
    v32 = 2835;       memcpy(hdr + 38, &v32, 4);
    v32 = 2835;       memcpy(hdr + 42, &v32, 4);
    if (fwrite(hdr, 1, sizeof hdr, f) != sizeof hdr) { fclose(f); return -1; }

    uint8_t *row = malloc((size_t)dst_row);
    if (!row) { fclose(f); return -1; }
    for (int y = HEIGHT - 1; y >= 0; y--) {
        const uint8_t *src = (const uint8_t *)shadow + (size_t)y * src_row;
        for (int x = 0; x < WIDTH; x++) {
            row[x * 3 + 0] = src[x * 4 + 0];
            row[x * 3 + 1] = src[x * 4 + 1];
            row[x * 3 + 2] = src[x * 4 + 2];
        }
        if (fwrite(row, 1, (size_t)dst_row, f) != (size_t)dst_row) { free(row); fclose(f); return -1; }
    }
    free(row);
    fclose(f);
    return 0;
}

void lvgl_port_poll(void)
{
    /* Dispatch queued events before prepare_read; never block on an empty queue. */
    while (wl_display_prepare_read(dsp) != 0) {
        if (wl_display_dispatch_pending(dsp) < 0) { dead = 1; return; }
    }
    struct pollfd p = {wl_display_get_fd(dsp), POLLIN, 0};
    flush_wire();
    int r = poll(&p, 1, 0);
    if (r > 0 && (p.revents & POLLIN)) {
        if (wl_display_read_events(dsp) < 0) { dead = 1; return; }
    } else {
        wl_display_cancel_read(dsp);
        if (r > 0 && (p.revents & (POLLERR | POLLHUP | POLLNVAL))) dead = 1;
    }
    if (wl_display_dispatch_pending(dsp) < 0) dead = 1;
    present();
    /* While a browser session owns the screen the keyboard must keep the touch
     * device: never re-grab here, or the OSK goes deaf and the browser becomes
     * untouchable (exit button included). */
    if (suspended || menu_paused) return;

    /* If the touch device could not be grabbed at start-up (an orphaned
     * lvgl-ui may still hold it), keep retrying: otherwise the desktop would
     * run with no input at all until the next restart. */
    if (tfd < 0) {
        static uint32_t next_try;
        uint32_t now = lvgl_port_millis();
        if (now >= next_try) {
            next_try = now + 1000;
            grab_touch();
            if (tfd >= 0) fprintf(stderr, "lvgl: touch acquired late\n");
        }
        if (tfd < 0) return;
    }
    struct input_event ev[64];
    ssize_t n;
    int locked = access("/tmp/storycam-screen-locked", F_OK) == 0;
    if (locked) { touch_state_reset(&touch); current.down = 0; }
    while ((n = read(tfd, ev, sizeof ev)) > 0) {
        if (locked) continue; /* drain without waking or dispatching */
        last_touch_ms = (int64_t)lvgl_port_millis();
        for (size_t i = 0; i < (size_t)n / sizeof ev[0]; i++)
            touch_state_feed(&touch, &ev[i]);
    }
    if (touch.overflow) {
        lv_indev_reset(indev, NULL);
        current.down = 0;
        touch.overflow = 0;
        fprintf(stderr, "lvgl: touch stream reset\n");
    }
}

/* 实际出帧计数（不是 LVGL 的 timer 频率，是真的 blit 到 shm 的整帧数） */
uint32_t lvgl_port_frames(void) { return frame_count; }
