#ifndef LVGL_PORT_H
#define LVGL_PORT_H
#include <stdint.h>

/* Platform layer: Wayland (wl_shm) display + evdev touch + LVGL tick.
 * No UI/logic knowledge. */
uint32_t lvgl_port_millis(void);
int lvgl_port_init(const char *title);
void lvgl_port_poll(void);
void lvgl_port_suspend(void);         /* unmap desktop and close touch fd */
void lvgl_port_menu_input(int pause); /* release raw touch to QS without unmapping */
int lvgl_port_resume(void);           /* remap and exclusively reacquire touch */
int lvgl_port_is_suspended(void);     /* 1 = 已交出屏幕（不读触摸） */
void lvgl_port_close(void);
int lvgl_port_alive(void);            /* 0 once the compositor connection is gone */
int64_t lvgl_port_idle_ms(void);      /* ms since the last touch event */
int lvgl_port_wait(uint32_t ms);      /* sleep, waking early on input/compositor events */
void lvgl_port_swallow_touch(void);   /* ignore the current press until release */
int lvgl_port_touch_points(int *x1, int *y1, int *x2, int *y2); /* 1 or 2 fingers */
int lvgl_port_snapshot(const char *path);   /* write the current frame as a 24-bit BMP */
uint32_t lvgl_port_frames(void);            /* 累计已上屏的整帧数（调试浮层算 FPS 用） */

#endif
