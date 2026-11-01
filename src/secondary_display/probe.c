/* Read-only Wayland output probe: does not create a surface or touch hardware. */
#include <stdio.h>
#include <string.h>
#include "wayland-client.h"

#define MAX_OUTPUTS 16
struct output_info {
    struct wl_output *object;
    unsigned registry_id;
    int width, height, refresh, x, y, transform;
};
static struct output_info outputs[MAX_OUTPUTS];
static unsigned count;

static void geometry(void *data, struct wl_output *o, int32_t x, int32_t y,
                     int32_t pw, int32_t ph, int32_t sub, const char *make,
                     const char *model, int32_t transform)
{
    struct output_info *p = data;
    (void)o; (void)pw; (void)ph; (void)sub; (void)make; (void)model;
    p->x = x; p->y = y; p->transform = transform;
}
static void mode(void *data, struct wl_output *o, uint32_t flags,
                 int32_t width, int32_t height, int32_t refresh)
{
    struct output_info *p = data;
    (void)o;
    if (flags & WL_OUTPUT_MODE_CURRENT) {
        p->width = width; p->height = height; p->refresh = refresh;
    }
}
static void done(void *data, struct wl_output *o) { (void)data; (void)o; }
static void scale(void *data, struct wl_output *o, int32_t factor)
{ (void)data; (void)o; (void)factor; }
static const struct wl_output_listener output_listener = {
    .geometry = geometry, .mode = mode, .done = done, .scale = scale,
};
static void global(void *data, struct wl_registry *registry, uint32_t name,
                   const char *interface, uint32_t version)
{
    (void)data;
    if (strcmp(interface, "wl_output") || count == MAX_OUTPUTS) return;
    struct output_info *p = &outputs[count++];
    p->registry_id = name;
    p->object = wl_registry_bind(registry, name, &wl_output_interface, version > 2 ? 2 : version);
    wl_output_add_listener(p->object, &output_listener, p);
}
static void removed(void *data, struct wl_registry *registry, uint32_t name)
{ (void)data; (void)registry; (void)name; }
static const struct wl_registry_listener registry_listener = { global, removed };

int main(void)
{
    struct wl_display *display = wl_display_connect(NULL);
    if (!display) { fprintf(stderr, "Cannot connect to Wayland\n"); return 1; }
    struct wl_registry *registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &registry_listener, NULL);
    if (wl_display_roundtrip(display) < 0 || wl_display_roundtrip(display) < 0) {
        fprintf(stderr, "Wayland roundtrip failed\n"); return 1;
    }
    for (unsigned i = 0; i < count; ++i) {
        struct output_info *p = &outputs[i];
        printf("output=%u mode=%dx%d refresh=%d position=%d,%d transform=%d\n",
               p->registry_id, p->width, p->height, p->refresh, p->x, p->y, p->transform);
        wl_output_destroy(p->object);
    }
    wl_registry_destroy(registry);
    wl_display_disconnect(display);
    return 0;
}
