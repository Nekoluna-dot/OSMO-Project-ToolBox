/* 最小 xdg-shell 客户端绑定（手写，仅探针所需接口）
 * 协议来源：wayland-protocols stable/xdg-shell/xdg-shell.xml
 * 只含 xdg_wm_base / xdg_surface / xdg_toplevel 的必需部分。
 */
#ifndef XDG_SHELL_MIN_H
#define XDG_SHELL_MIN_H
#include "wayland-client.h"

struct xdg_wm_base;
struct xdg_surface;
struct xdg_toplevel;
struct xdg_positioner;
struct xdg_popup;

/* ---- xdg_wm_base ---- */
struct xdg_wm_base_listener {
    void (*ping)(void *data, struct xdg_wm_base *xdg_wm_base, uint32_t serial);
};
void xdg_wm_base_add_listener(struct xdg_wm_base *m,
    const struct xdg_wm_base_listener *l, void *data);
struct xdg_surface *xdg_wm_base_get_xdg_surface(struct xdg_wm_base *m,
    struct wl_surface *surface);
void xdg_wm_base_pong(struct xdg_wm_base *m, uint32_t serial);
void xdg_wm_base_destroy(struct xdg_wm_base *m);
struct xdg_positioner *xdg_wm_base_create_positioner(struct xdg_wm_base *m);
extern const struct wl_interface xdg_wm_base_interface;

/* ---- xdg_positioner ---- */
void xdg_positioner_set_size(struct xdg_positioner *p, int32_t w, int32_t h);
void xdg_positioner_set_anchor_rect(struct xdg_positioner *p,
    int32_t x, int32_t y, int32_t w, int32_t h);
void xdg_positioner_set_anchor(struct xdg_positioner *p, uint32_t anchor);
void xdg_positioner_set_gravity(struct xdg_positioner *p, uint32_t gravity);
void xdg_positioner_set_constraint_adjustment(struct xdg_positioner *p, uint32_t adj);
void xdg_positioner_set_offset(struct xdg_positioner *p, int32_t x, int32_t y);
void xdg_positioner_destroy(struct xdg_positioner *p);
extern const struct wl_interface xdg_positioner_interface;

/* ---- xdg_popup ---- */
struct xdg_popup_listener {
    void (*configure)(void *data, struct xdg_popup *p,
                      int32_t x, int32_t y, int32_t w, int32_t h);
    void (*popup_done)(void *data, struct xdg_popup *p);
    void (*repositioned)(void *data, struct xdg_popup *p, uint32_t serial);
};
void xdg_popup_add_listener(struct xdg_popup *p,
    const struct xdg_popup_listener *l, void *data);
void xdg_popup_grab(struct xdg_popup *p, struct wl_seat *seat, uint32_t serial);
void xdg_popup_destroy(struct xdg_popup *p);
extern const struct wl_interface xdg_popup_interface;

/* ---- xdg_surface ---- */
struct xdg_surface_listener {
    void (*configure)(void *data, struct xdg_surface *xdg_surface, uint32_t serial);
};
void xdg_surface_add_listener(struct xdg_surface *s,
    const struct xdg_surface_listener *l, void *data);
struct xdg_toplevel *xdg_surface_get_toplevel(struct xdg_surface *s);
struct xdg_popup *xdg_surface_get_popup(struct xdg_surface *s,
    struct xdg_surface *parent, struct xdg_positioner *positioner);
void xdg_surface_set_window_geometry(struct xdg_surface *s,
    int32_t x, int32_t y, int32_t w, int32_t h);
void xdg_surface_ack_configure(struct xdg_surface *s, uint32_t serial);
void xdg_surface_destroy(struct xdg_surface *s);
extern const struct wl_interface xdg_surface_interface;

/* ---- xdg_toplevel ---- */
struct xdg_toplevel_listener {
    void (*configure)(void *data, struct xdg_toplevel *t,
                      int32_t width, int32_t height, struct wl_array *states);
    void (*close)(void *data, struct xdg_toplevel *t);
    void (*configure_bounds)(void *data, struct xdg_toplevel *t,
                             int32_t width, int32_t height);
    void (*wm_capabilities)(void *data, struct xdg_toplevel *t,
                            struct wl_array *capabilities);
};
void xdg_toplevel_add_listener(struct xdg_toplevel *t,
    const struct xdg_toplevel_listener *l, void *data);
void xdg_toplevel_set_title(struct xdg_toplevel *t, const char *title);
void xdg_toplevel_set_app_id(struct xdg_toplevel *t, const char *app_id);
void xdg_toplevel_set_fullscreen(struct xdg_toplevel *t, struct wl_output *output);
void xdg_toplevel_set_position(struct xdg_toplevel *t, int32_t x, int32_t y);
void xdg_toplevel_destroy(struct xdg_toplevel *t);
extern const struct wl_interface xdg_toplevel_interface;

#endif
