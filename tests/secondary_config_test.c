#include "config.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    assert(argc == 2);
    const char *path = argv[1];
    unlink(path);
    struct secondary_config cfg;
    assert(secondary_config_read(path, &cfg) == -1);
    assert(cfg.enabled == 0 && cfg.timeout == 30 && cfg.brightness == SECONDARY_BRIGHTNESS_DEFAULT);
    cfg.enabled = 1; cfg.timeout = 60; cfg.brightness = 77;
    assert(secondary_config_write(path, &cfg) == 0);
    cfg.enabled = 0; cfg.timeout = 0; cfg.brightness = 0;
    assert(secondary_config_read(path, &cfg) == 0);
    assert(cfg.enabled == 1 && cfg.timeout == 60 && cfg.brightness == 77);
    cfg.timeout = -1;
    assert(secondary_config_write(path, &cfg) != 0);
    cfg.brightness = 1;
    assert(secondary_config_write(path, &cfg) != 0);
    assert(secondary_config_read(path, &cfg) == 0);
    assert(cfg.enabled == 1 && cfg.timeout == 60 && cfg.brightness == 77);
    unlink(path);
    puts("secondary config tests passed");
    return 0;
}
