#ifndef TOUCH_STATE_H
#define TOUCH_STATE_H
#include <linux/input.h>

/* Linux input packet decoder. No LVGL or business-logic dependencies. */
struct touch_sample { int x, y, down; };
#define TOUCH_QUEUE_SIZE 256
struct touch_state {
    int rx, ry, down, rx2, ry2, down2, slot, dropped, overflow;
    unsigned head, count;
    struct touch_sample last, queue[TOUCH_QUEUE_SIZE];
};
void touch_state_reset(struct touch_state *s);
void touch_state_feed(struct touch_state *s, const struct input_event *ev);
int touch_state_pop(struct touch_state *s, struct touch_sample *out);
#endif
