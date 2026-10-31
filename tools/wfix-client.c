/* wfix-client.c — LD_PRELOAD for standard Wayland clients on DJI's weston.
 *
 * DJI patched xdg_toplevel (an extra request), so weston's request table does
 * not line up with a standard client's: GStreamer's waylandsink calls
 * xdg_toplevel.resize() and weston answers
 *     "message too short, object (N), message resize(?ouu)"
 * then drops the connection — the video never gets a window (audio keeps
 * playing, which is exactly the "sound but no picture" symptom).
 *
 * libwfix.so fixes the compositor side for the requests it knows about, but
 * resize still slips through, so drop that one request on the client side.
 * DJI's kiosk shell makes every toplevel fullscreen anyway, so a client that
 * cannot ask for a size loses nothing.
 *
 * Build: zig cc -shared -fPIC -O2 -o wfix-client.so wfix-client.c
 * Use:   LD_PRELOAD=/path/wfix-client.so gst-play-1.0 ...
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

struct wl_message_h {
    const char *name;
    const char *signature;
    const void *types;
};

struct wl_interface_h {
    const char *name;
    int version;
    int method_count;
    const struct wl_message_h *methods;
    int event_count;
    const struct wl_message_h *events;
};

union wl_argument {
    int32_t i;
    uint32_t u;
    int32_t f;
    const char *s;
    void *o;
    uint32_t n;
    void *a;
    int32_t h;
};

typedef void *(*marshal_t)(void *proxy, uint32_t opcode, const void *interface,
                           uint32_t version, uint32_t flags, union wl_argument *args);

static int resize_opcode(const struct wl_interface_h *ifc)
{
    if (!ifc || !ifc->name || strcmp(ifc->name, "xdg_toplevel") != 0)
        return -1;
    for (int i = 0; i < ifc->method_count; i++)
        if (ifc->methods[i].name && !strcmp(ifc->methods[i].name, "resize"))
            return i;
    return -1;
}

void *wl_proxy_marshal_array_flags(void *proxy, uint32_t opcode, const void *interface,
                                   uint32_t version, uint32_t flags, union wl_argument *args)
{
    static marshal_t real;
    if (!real)
        real = (marshal_t)dlsym(RTLD_NEXT, "wl_proxy_marshal_array_flags");

    const struct wl_interface_h *ifc = (const struct wl_interface_h *)interface;
    if (ifc && opcode == (uint32_t)resize_opcode(ifc)) {
        static int logged;
        if (!logged) {
            logged = 1;
            FILE *f = fopen("/tmp/wfix-client.log", "a");
            if (f) {
                fprintf(f, "dropped xdg_toplevel.resize (opcode %u)\n", opcode);
                fclose(f);
            }
        }
        return NULL;                        /* swallow it */
    }
    return real(proxy, opcode, interface, version, flags, args);
}
