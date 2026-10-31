/* Aggregate the SoC thermal zones into battery / CPU / GPU temperatures.
 * One directory scan per call (~100 small sysfs reads, well under a ms). */
#include "thermal.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ZDIR "/sys/class/thermal"

static int read_int(const char *path)
{
    FILE *f = fopen(path, "r");
    int v = -1;
    if (!f) return -1;
    if (fscanf(f, "%d", &v) != 1) v = -1;
    fclose(f);
    return v;
}

static void read_str(const char *path, char *out, size_t n)
{
    out[0] = 0;
    FILE *f = fopen(path, "r");
    if (!f) return;
    if (!fgets(out, (int)n, f)) out[0] = 0;
    fclose(f);
    out[strcspn(out, "\r\n")] = 0;
}

void thermal_read(struct thermal *t)
{
    t->battery = t->cpu = t->gpu = -1;
    DIR *d = opendir(ZDIR);
    if (!d) return;
    struct dirent *e;
    char p[160], nm[32];
    while ((e = readdir(d)) != NULL) {
        if (strncmp(e->d_name, "thermal_zone", 12) != 0) continue;
        snprintf(p, sizeof p, ZDIR "/%s/type", e->d_name);
        read_str(p, nm, sizeof nm);
        if (!nm[0]) continue;
        snprintf(p, sizeof p, ZDIR "/%s/temp", e->d_name);
        int v = read_int(p);
        if (v <= -20000 || v >= 200000) continue;      /* absent / invalid */
        if (!strcmp(nm, "battery")) {
            if (v > t->battery) t->battery = v;
        } else if (!strncmp(nm, "cpu", 3) || !strncmp(nm, "cpuss", 5)) {
            if (v > t->cpu) t->cpu = v;
        } else if (!strncmp(nm, "gpuss", 5)) {
            if (v > t->gpu) t->gpu = v;
        }
    }
    closedir(d);
}
