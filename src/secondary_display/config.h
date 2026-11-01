#ifndef STORYCAM_SECONDARY_CONFIG_H
#define STORYCAM_SECONDARY_CONFIG_H
struct secondary_config { int enabled; int timeout; };
#define SECONDARY_CONFIG_PATH "/mnt/media_rw/emulated/StoryCam/secondary-display.cfg"
int secondary_config_read(const char *path, struct secondary_config *config);
int secondary_config_write(const char *path, const struct secondary_config *config);
#endif
