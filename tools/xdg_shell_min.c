/* 最小 xdg-shell 客户端实现（手写，仅探针所需接口） */
#include "xdg_shell_min.h"
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

/* ---------------- xdg_wm_base ----------------
 * get_xdg_surface(new_id xdg_surface, object wl_surface):
 *   type array entries: [0]=new_id 接口留在 marshal 参数里 → NULL
 *                       [1]=surface 对象类型 → &wl_surface_interface
 */
static const struct wl_interface *xdg_wm_base_types[] = {
    NULL,
    &wl_surface_interface,
};

static const struct wl_message xdg_wm_base_requests[] = {
    { "destroy",           "",     NULL },
    { "create_positioner", "n",    NULL },   /* 探针不用 */
    { "get_xdg_surface",   "no",   xdg_wm_base_types },
    { "pong",              "u",    NULL },
};
static const struct wl_message xdg_wm_base_events[] = {
    { "ping", "u", NULL },
};

const struct wl_interface xdg_wm_base_interface = {
    "xdg_wm_base", 7,
    4, xdg_wm_base_requests,
    1, xdg_wm_base_events,
};

/* ---------------- xdg_surface ---------------- */
static const struct wl_message xdg_surface_requests[] = {
    { "destroy",             "",   NULL },
    { "get_toplevel",        "n",  NULL },  /* new_id; interface filled via marshal suffix */
    { "get_popup",           "noo",NULL },
    { "set_window_geometry", "iiii",NULL },
    { "ack_configure",       "u",  NULL },
};
static const struct wl_message xdg_surface_events[] = {
    { "configure", "u", NULL },
};

const struct wl_interface xdg_surface_interface = {
    "xdg_surface", 7,
    5, xdg_surface_requests,
    1, xdg_surface_events,
};

/* ---------------- xdg_toplevel ---------------- */
static const struct wl_message xdg_toplevel_requests[] = {
    { "destroy",           "",    NULL },
    { "set_parent",        "?o",  NULL },
    { "set_title",         "s",   NULL },
    { "set_app_id",        "s",   NULL },
    { "show_window_menu",  "ouii",NULL },
    { "move",              "ou",  NULL },
    /* ★ DJI 定制扩展：set_position(ii) —— 插在 move 之后，故后续请求全部 +1 */
#ifndef XDG_SHELL_STANDARD
    { "set_position",      "ii",  NULL },
#endif
    { "resize",            "ouu", NULL },
    { "set_max_size",      "ii",  NULL },
    { "set_min_size",      "ii",  NULL },
    { "set_maximized",     "",    NULL },
    { "unset_maximized",   "",    NULL },
    { "set_fullscreen",    "?o",  NULL },
    { "unset_fullscreen",  "",    NULL },
    { "set_minimized",     "",    NULL },
};
static const struct wl_message xdg_toplevel_events[] = {
    { "configure",        "iia", NULL },
    { "close",            "",    NULL },
    { "configure_bounds", "ii",  NULL },
    { "wm_capabilities",  "a",   NULL },
};

const struct wl_interface xdg_toplevel_interface = {
    "xdg_toplevel", 7,
    sizeof xdg_toplevel_requests / sizeof xdg_toplevel_requests[0], xdg_toplevel_requests,
    4, xdg_toplevel_events,
};

/* ---------------- marshal helpers ---------------- */
void xdg_wm_base_add_listener(struct xdg_wm_base *m,
    const struct xdg_wm_base_listener *l, void *data)
{
    wl_proxy_add_listener((struct wl_proxy *)m, (void (**)(void))l, data);
}
struct xdg_surface *xdg_wm_base_get_xdg_surface(struct xdg_wm_base *m,
    struct wl_surface *surface)
{
    struct wl_proxy *id;
    id = wl_proxy_marshal_constructor((struct wl_proxy *)m, 2,
        &xdg_surface_interface, NULL, surface);
    return (struct xdg_surface *)id;
}
void xdg_wm_base_pong(struct xdg_wm_base *m, uint32_t serial)
{
    wl_proxy_marshal((struct wl_proxy *)m, 3, serial);
}
void xdg_wm_base_destroy(struct xdg_wm_base *m)
{
    wl_proxy_marshal((struct wl_proxy *)m, 0);
    wl_proxy_destroy((struct wl_proxy *)m);
}

void xdg_surface_add_listener(struct xdg_surface *s,
    const struct xdg_surface_listener *l, void *data)
{
    wl_proxy_add_listener((struct wl_proxy *)s, (void (**)(void))l, data);
}
struct xdg_toplevel *xdg_surface_get_toplevel(struct xdg_surface *s)
{
    struct wl_proxy *id;
    id = wl_proxy_marshal_constructor((struct wl_proxy *)s, 1,
        &xdg_toplevel_interface, NULL);
    return (struct xdg_toplevel *)id;
}
void xdg_surface_ack_configure(struct xdg_surface *s, uint32_t serial)
{
    wl_proxy_marshal((struct wl_proxy *)s, 4, serial);
}
void xdg_surface_destroy(struct xdg_surface *s)
{
    wl_proxy_marshal((struct wl_proxy *)s, 0);
    wl_proxy_destroy((struct wl_proxy *)s);
}

void xdg_toplevel_add_listener(struct xdg_toplevel *t,
    const struct xdg_toplevel_listener *l, void *data)
{
    wl_proxy_add_listener((struct wl_proxy *)t, (void (**)(void))l, data);
}
void xdg_toplevel_set_title(struct xdg_toplevel *t, const char *title)
{
    wl_proxy_marshal((struct wl_proxy *)t, 2, title);
}
void xdg_toplevel_set_app_id(struct xdg_toplevel *t, const char *app_id)
{
    wl_proxy_marshal((struct wl_proxy *)t, 3, app_id);
}
void xdg_toplevel_set_fullscreen(struct xdg_toplevel *t, struct wl_output *output)
{
    /* weston(DJI) 定制接口：set_position 插入后，set_fullscreen = opcode 12 */
#ifdef XDG_SHELL_STANDARD
    wl_proxy_marshal((struct wl_proxy *)t, 11, output);
#else
    wl_proxy_marshal((struct wl_proxy *)t, 12, output);
#endif
}
void xdg_toplevel_set_position(struct xdg_toplevel *t, int32_t x, int32_t y)
{
    /* DJI 定制扩展请求，opcode 6（move 之后插入） */
    wl_proxy_marshal((struct wl_proxy *)t, 6, x, y);
}
void xdg_toplevel_destroy(struct xdg_toplevel *t)
{
    wl_proxy_marshal((struct wl_proxy *)t, 0);
    wl_proxy_destroy((struct wl_proxy *)t);
}

/* ---------------- xdg_positioner ---------------- */
static const struct wl_message xdg_positioner_requests[] = {
    { "destroy",                 "",    NULL },
    { "set_size",                "ii",  NULL },
    { "set_anchor_rect",         "iiii",NULL },
    { "set_anchor",              "u",   NULL },
    { "set_gravity",             "u",   NULL },
    { "set_constraint_adjustment","u",  NULL },
    { "set_offset",              "ii",  NULL },
    { "set_reactive",            "3",   NULL },
    { "set_parent_size",         "3ii", NULL },
    { "set_parent_configure",    "3u",  NULL },
};

const struct wl_interface xdg_positioner_interface = {
    "xdg_positioner", 7,
    10, xdg_positioner_requests,
    0, NULL,
};

struct xdg_positioner *xdg_wm_base_create_positioner(struct xdg_wm_base *m)
{
    struct wl_proxy *id;
    id = wl_proxy_marshal_constructor((struct wl_proxy *)m, 1,
        &xdg_positioner_interface, NULL);
    return (struct xdg_positioner *)id;
}
void xdg_positioner_set_size(struct xdg_positioner *p, int32_t w, int32_t h)
{ wl_proxy_marshal((struct wl_proxy *)p, 1, w, h); }
void xdg_positioner_set_anchor_rect(struct xdg_positioner *p,
    int32_t x, int32_t y, int32_t w, int32_t h)
{ wl_proxy_marshal((struct wl_proxy *)p, 2, x, y, w, h); }
void xdg_positioner_set_anchor(struct xdg_positioner *p, uint32_t anchor)
{ wl_proxy_marshal((struct wl_proxy *)p, 3, anchor); }
void xdg_positioner_set_gravity(struct xdg_positioner *p, uint32_t gravity)
{ wl_proxy_marshal((struct wl_proxy *)p, 4, gravity); }
void xdg_positioner_set_constraint_adjustment(struct xdg_positioner *p, uint32_t adj)
{ wl_proxy_marshal((struct wl_proxy *)p, 5, adj); }
void xdg_positioner_set_offset(struct xdg_positioner *p, int32_t x, int32_t y)
{ wl_proxy_marshal((struct wl_proxy *)p, 6, x, y); }
void xdg_positioner_destroy(struct xdg_positioner *p)
{
    wl_proxy_marshal((struct wl_proxy *)p, 0);
    wl_proxy_destroy((struct wl_proxy *)p);
}

/* ---------------- xdg_surface::get_popup ---------------- */
struct xdg_popup *xdg_surface_get_popup(struct xdg_surface *s,
    struct xdg_surface *parent, struct xdg_positioner *positioner)
{
    struct wl_proxy *id;
    id = wl_proxy_marshal_constructor((struct wl_proxy *)s, 2,
        &xdg_popup_interface, NULL, parent, positioner);
    return (struct xdg_popup *)id;
}
void xdg_surface_set_window_geometry(struct xdg_surface *s,
    int32_t x, int32_t y, int32_t w, int32_t h)
{ wl_proxy_marshal((struct wl_proxy *)s, 3, x, y, w, h); }

/* ---------------- xdg_popup ---------------- */
static const struct wl_message xdg_popup_requests[] = {
    { "destroy",    "",    NULL },
    { "grab",       "ou",  NULL },
    { "reposition", "3ou", NULL },
};
static const struct wl_message xdg_popup_events[] = {
    { "configure",     "iiii", NULL },
    { "popup_done",    "",     NULL },
    { "repositioned",  "3u",   NULL },
};

const struct wl_interface xdg_popup_interface = {
    "xdg_popup", 7,
    3, xdg_popup_requests,
    3, xdg_popup_events,
};

void xdg_popup_add_listener(struct xdg_popup *p,
    const struct xdg_popup_listener *l, void *data)
{ wl_proxy_add_listener((struct wl_proxy *)p, (void (**)(void))l, data); }
void xdg_popup_grab(struct xdg_popup *p, struct wl_seat *seat, uint32_t serial)
{ wl_proxy_marshal((struct wl_proxy *)p, 1, seat, serial); }
void xdg_popup_destroy(struct xdg_popup *p)
{
    wl_proxy_marshal((struct wl_proxy *)p, 0);
    wl_proxy_destroy((struct wl_proxy *)p);
}
