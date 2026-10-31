/* libwfix.c — LD_PRELOAD for DJI weston 10.0.2.
 *
 * Two fixes for running standard clients (Chrome) that the stock compositor
 * breaks on:
 *
 * 1) DJI's xdg_toplevel has a non-standard `set_position(uu)` inserted at
 *    opcode 6, shifting every later request by one relative to standard
 *    xdg-shell.  We remove that entry from both the demarshal method table
 *    (wl_interface.methods) and the dispatch implementation table (the array
 *    passed to wl_resource_set_implementation), so opcodes line up again.
 *
 * 2) weston's xdg-shell marks the wl_seat argument of move/resize/
 *    show_window_menu non-nullable, but this compositor exposes no wl_seat at
 *    all, so clients send NULL and get disconnected.  We prefix those
 *    signatures with '?' to make the argument nullable.
 *
 * libweston-desktop is dlopened by weston, so we retry from a background
 * thread.  Everything fails silently.
 */
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <pthread.h>
#include <dlfcn.h>
#include <sys/mman.h>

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

struct wl_object_hdr {
    const struct wl_interface_h *interface;
    const void *implementation;
    uint32_t id;
};

struct range { uintptr_t lo, hi; int wd; };

static struct range g_ranges[2048];
static int g_nrange;
static char g_sig[8][16];
static int g_nsig;
static const struct wl_interface_h *g_iface;
static int g_setpos = -1;

static void wlog(const char *fmt, ...)
{
    FILE *f = fopen("/tmp/wfix.log", "a");
    if (!f)
        return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fclose(f);
}

static int is_wd(const char *p) { return strstr(p, "libweston-desktop") != NULL; }

static int ptr_ok(uintptr_t a, size_t n)
{
    for (int i = 0; i < g_nrange; i++)
        if (g_ranges[i].wd && a >= g_ranges[i].lo && a + n <= g_ranges[i].hi)
            return 1;
    return 0;
}

static void make_writable(void *p, size_t n)
{
    uintptr_t a = (uintptr_t)p & ~(uintptr_t)4095;
    uintptr_t b = ((uintptr_t)p + n + 4095) & ~(uintptr_t)4095;
    mprotect((void *)a, b - a, PROT_READ | PROT_WRITE);
}

static int parse_maps(void)
{
    FILE *f = fopen("/proc/self/maps", "r");
    if (!f)
        return 0;
    g_nrange = 0;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        unsigned long lo, hi;
        char perms[8] = {0};
        if (sscanf(line, "%lx-%lx %7s", &lo, &hi, perms) != 3)
            continue;
        if (perms[0] != 'r')
            continue;
        if (g_nrange < 2048) {
            g_ranges[g_nrange].lo = lo;
            g_ranges[g_nrange].hi = hi;
            g_ranges[g_nrange].wd = is_wd(line);
            g_nrange++;
        }
    }
    fclose(f);
    return 1;
}

/* remove an interface method entry (used for set_position) */
static void drop_method(struct wl_interface_h *ifc, int k)
{
    int n = ifc->method_count;
    if (k < 0 || k >= n)
        return;
    struct wl_message_h *m = (struct wl_message_h *)ifc->methods;
    make_writable(m, (size_t)n * sizeof *m);
    for (int i = k; i < n - 1; i++)
        m[i] = m[i + 1];
    make_writable(ifc, sizeof *ifc);
    ifc->method_count = n - 1;
    wlog("dropped method[%d]\n", k);
}

static void make_nullable(struct wl_interface_h *ifc)
{
    struct wl_message_h *m = (struct wl_message_h *)ifc->methods;
    for (int i = 0; i < ifc->method_count; i++) {
        const char *nm = m[i].name, *sg = m[i].signature;
        if (!ptr_ok((uintptr_t)nm, 1) || !ptr_ok((uintptr_t)sg, 1))
            continue;
        if (strcmp(nm, "resize") && strcmp(nm, "move") &&
            strcmp(nm, "show_window_menu"))
            continue;
        if (sg[0] != 'o' || g_nsig >= 8)
            continue;
        snprintf(g_sig[g_nsig], sizeof g_sig[0], "?%s", sg);
        make_writable(&m[i].signature, sizeof m[i].signature);
        m[i].signature = g_sig[g_nsig];
        wlog("nullable %s.%s %s -> %s\n", ifc->name ? ifc->name : "?",
             nm, sg, g_sig[g_nsig]);
        g_nsig++;
    }
}

static void fix_interface(struct wl_interface_h *ifc)
{
    if (!ifc || ifc->method_count <= 0 || ifc->method_count > 64)
        return;
    if (!ptr_ok((uintptr_t)ifc->methods,
                (size_t)ifc->method_count * sizeof(struct wl_message_h)))
        return;
    g_setpos = -1;
    for (int i = 0; i < ifc->method_count; i++) {
        const struct wl_message_h *m = &ifc->methods[i];
        if (ptr_ok((uintptr_t)m->name, 1) && !strcmp(m->name, "set_position"))
            g_setpos = i;
    }
    if (g_setpos >= 0)
        drop_method(ifc, g_setpos);
    make_nullable(ifc);
}

static void find_interface(void)
{
    size_t nl = strlen("xdg_toplevel");
    for (int i = 0; i < g_nrange; i++) {
        if (!g_ranges[i].wd)
            continue;
        const unsigned char *p = (const unsigned char *)g_ranges[i].lo;
        size_t len = g_ranges[i].hi - g_ranges[i].lo;
        for (size_t o = 0; o + nl + 1 <= len; o++) {
            if (p[o] != (unsigned char)'x')
                continue;
            if (memcmp(p + o, "xdg_toplevel", nl + 1) != 0)
                continue;
            uintptr_t saddr = (uintptr_t)(p + o);
            for (int j = 0; j < g_nrange; j++) {
                if (!g_ranges[j].wd)
                    continue;
                for (uintptr_t a = g_ranges[j].lo;
                     a + sizeof(uintptr_t) <= g_ranges[j].hi;
                     a += sizeof(uintptr_t)) {
                    if (*(uintptr_t *)a != saddr)
                        continue;
                    if (a + sizeof(struct wl_interface_h) > g_ranges[j].hi)
                        continue;
                    struct wl_interface_h *ifc = (struct wl_interface_h *)a;
                    if (ifc->name != (const char *)saddr)
                        continue;
                    if (ifc->version < 1 || ifc->version > 7)
                        continue;
                    if (ifc->method_count < 1 || ifc->method_count > 32)
                        continue;
                    g_iface = ifc;
                    return;
                }
            }
        }
    }
}

static int patch_once(void)
{
    if (g_iface)
        return 1;
    parse_maps();
    find_interface();
    if (!g_iface)
        return 0;
    fix_interface(g_iface);
    return 1;
}

/* ---- capture the dispatch implementation table for xdg_toplevel ---- */
typedef void (*wsif_t)(void *, const void *, void *, void *);
static int g_impl_done;

void wl_resource_set_implementation(void *resource, const void *implementation,
                                    void *data, void *destroy)
{
    static wsif_t real;
    if (!real)
        real = (wsif_t)dlsym(RTLD_NEXT, "wl_resource_set_implementation");

    if (!g_impl_done && resource && implementation) {
        const struct wl_object_hdr *hdr = (const struct wl_object_hdr *)resource;
        const struct wl_interface_h *ifc = hdr->interface;
        if (ifc && ifc->name && !strcmp(ifc->name, "xdg_toplevel")) {
            int k = g_setpos;
            if (k < 0) {
                struct wl_message_h *mm = (struct wl_message_h *)ifc->methods;
                for (int i = 0; i < ifc->method_count; i++)
                    if (ptr_ok((uintptr_t)mm[i].name, 1) &&
                        !strcmp(mm[i].name, "set_position"))
                        k = i;
            }
            if (k >= 0) {
                void **impl = (void **)implementation;
                const int n = 15; /* weston's original request count */
                make_writable(impl, (size_t)n * sizeof *impl);
                for (int i = k; i < n - 1; i++)
                    impl[i] = impl[i + 1];
                wlog("shifted impl at %d (n=%d)\n", k, n);
                g_impl_done = 1;
            }
        }
    }
    real(resource, implementation, data, destroy);
}

static void *retry_runner(void *arg)
{
    (void)arg;
    for (int i = 0; i < 60; i++) {
        usleep(500 * 1000);
        if (patch_once())
            break;
    }
    return NULL;
}

__attribute__((constructor))
static void wfix_init(void)
{
    if (patch_once())
        return;
    pthread_t th;
    if (pthread_create(&th, NULL, retry_runner, NULL) == 0)
        pthread_detach(th);
}
