/* wlfix.c — swallow xdg_toplevel.move/resize requests carrying a NULL seat.
 *
 * JWeston (weston 10, DJI sdm-backend) declares the wl_seat arg of
 * xdg_toplevel.move/resize as non-nullable and disconnects any client that
 * sends NULL.  This compositor exposes no wl_seat at all, so Chrome always
 * sends NULL and gets killed at window map time.  We interpose the public
 * marshal entry Chrome calls, drop just those two seat-less requests, and
 * forward everything else unchanged.
 *
 * No dependency on libwayland symbols at load time: the interface name and
 * method signature are read straight from the proxy/interface structs.
 */
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>
#include <wayland-client.h>

#define MAX_ARGS 20

/* libwayland ABI: struct wl_proxy { struct wl_object object; ... } */
struct wl_object_hdr {
    const struct wl_interface *interface;
    const void *message;
    uint32_t id;
};

typedef struct wl_proxy *(*maf_t)(struct wl_proxy *, uint32_t,
                                  const struct wl_interface *, uint32_t,
                                  uint32_t, union wl_argument *);

static maf_t real_array_flags(void)
{
    static maf_t real;
    if (!real)
        real = (maf_t)dlsym(RTLD_NEXT, "wl_proxy_marshal_array_flags");
    return real;
}

static void args_from_va(const char *sig, union wl_argument *args, va_list ap)
{
    int i;
    const char *p = sig;

    for (i = 0; i < MAX_ARGS; i++) {
        char c = *p++;
        switch (c) {
        case 'i': args[i].i = va_arg(ap, int32_t); break;
        case 'u': args[i].u = va_arg(ap, uint32_t); break;
        case 'f': args[i].f = va_arg(ap, int32_t); break;
        case 's': args[i].s = va_arg(ap, const char *); break;
        case 'o': args[i].o = va_arg(ap, void *); break;
        case 'n': args[i].o = va_arg(ap, void *); break;
        case 'a': args[i].a = va_arg(ap, void *); break;
        case 'h': args[i].h = va_arg(ap, int32_t); break;
        case '?': i--; break;      /* nullable marker: no va_arg */
        case '\0': return;
        default: return;
        }
    }
}

struct wl_proxy *wl_proxy_marshal_flags(struct wl_proxy *proxy, uint32_t opcode,
                                        const struct wl_interface *interface,
                                        uint32_t version, uint32_t flags, ...)
{
    union wl_argument args[MAX_ARGS];
    const struct wl_interface *ifc = NULL;
    const char *sig = NULL;

    memset(args, 0, sizeof args);
    if (proxy) {
        const struct wl_object_hdr *hdr = (const struct wl_object_hdr *)proxy;
        ifc = hdr->interface;
        if (ifc && ifc->methods && opcode < (uint32_t)ifc->method_count)
            sig = ifc->methods[opcode].signature;
    }

    va_list ap;
    va_start(ap, flags);
    if (sig)
        args_from_va(sig, args, ap);
    va_end(ap);

    if (ifc && ifc->name && strcmp(ifc->name, "xdg_toplevel") == 0 &&
        (opcode == 5 /*move*/ || opcode == 6 /*resize*/) && args[0].o == NULL)
        return NULL;

    if (getenv("WLFIX_DEBUG")) {
        static int n;
        if (n++ < 40)
            fprintf(stderr, "WLFIX op=%u ifc=%s seat0=%p\n", opcode,
                    ifc && ifc->name ? ifc->name : "?", (void *)args[0].o);
    }

    return real_array_flags()(proxy, opcode, interface, version, flags, args);
}

/* Also catch any direct array-flags path (e.g. internal / poll-based). */
struct wl_proxy *wl_proxy_marshal_array_flags(struct wl_proxy *proxy,
                                              uint32_t opcode,
                                              const struct wl_interface *interface,
                                              uint32_t version, uint32_t flags,
                                              union wl_argument *args)
{
    if (proxy) {
        const struct wl_object_hdr *hdr = (const struct wl_object_hdr *)proxy;
        const struct wl_interface *ifc = hdr->interface;
        if (ifc && ifc->name && strcmp(ifc->name, "xdg_toplevel") == 0 &&
            (opcode == 5 || opcode == 6) && (!args || args[0].o == NULL))
            return NULL;
    }
    return real_array_flags()(proxy, opcode, interface, version, flags, args);
}
