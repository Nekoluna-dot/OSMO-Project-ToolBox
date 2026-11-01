#define _POSIX_C_SOURCE 200809L
#include "config.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int secondary_config_read(const char *path, struct secondary_config *config)
{
    config->enabled = 0; config->timeout = 30;
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char line[128], extra;
    int v;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "enabled=%d %c", &v, &extra) == 1 && (v == 0 || v == 1)) config->enabled = v;
        if (sscanf(line, "timeout=%d %c", &v, &extra) == 1 && v >= 0 && v <= 3600) config->timeout = v;
    }
    fclose(f);
    return 0;
}

int secondary_config_write(const char *path, const struct secondary_config *config)
{
    if ((config->enabled != 0 && config->enabled != 1) || config->timeout < 0 || config->timeout > 3600) return -1;
    char temp[512];
    if (snprintf(temp, sizeof temp, "%s.tmp.XXXXXX", path) >= (int)sizeof temp) return -1;
    int fd = mkstemp(temp);
    if (fd < 0) return -1;
    FILE *f = fdopen(fd, "w");
    if (!f) { close(fd); unlink(temp); return -1; }
    int ok = fprintf(f, "enabled=%d\ntimeout=%d\n", config->enabled, config->timeout) > 0;
    if (fflush(f) != 0 || fsync(fd) != 0) ok = 0;
    if (fclose(f) != 0) ok = 0;
    if (ok && rename(temp, path) == 0) return 0;
    unlink(temp);
    return -1;
}
