#ifndef STORYCAM_SECONDARY_CONFIG_H
#define STORYCAM_SECONDARY_CONFIG_H
struct secondary_config {
    int enabled;     /* 0 = disabled, 1 = enabled */
    int timeout;     /* auto screen-off seconds, 0 = never */
    int brightness;  /* small screen backlight percent when lit, 2..100 */
};
#define SECONDARY_CONFIG_PATH "/mnt/media_rw/emulated/StoryCam/secondary-display.cfg"
#define SECONDARY_BRIGHTNESS_DEFAULT 38   /* matches the previous fixed on-level (96/255) */
int secondary_config_read(const char *path, struct secondary_config *config);
int secondary_config_write(const char *path, const struct secondary_config *config);
#endif
