#include "touch_state.h"
#include <string.h>

void touch_state_reset(struct touch_state *s)
{
    memset(s, 0, sizeof *s);
    s->rx = 399;
}

static int clamp(int n, int max) { return n < 0 ? 0 : n > max ? max : n; }

void touch_state_feed(struct touch_state *s, const struct input_event *ev)
{
    if (ev->type == EV_SYN && ev->code == SYN_DROPPED) {
        s->dropped = 1;
        s->count = 0;
        s->overflow = 1;  /* caller resets the LVGL gesture without generating a click */
        return;
    }
    if (s->dropped) {
        if (ev->type == EV_SYN && ev->code == SYN_REPORT) {
            s->dropped = 0;
            s->down = 0;
            s->last.down = 0;
        }
        return;
    }
    if (ev->type == EV_ABS) {
        if (ev->code == ABS_MT_SLOT) s->slot = ev->value;
        else if (s->slot == 0) {
            if (ev->code == ABS_MT_POSITION_X) s->rx = ev->value;
            else if (ev->code == ABS_MT_POSITION_Y) s->ry = ev->value;
            else if (ev->code == ABS_MT_TRACKING_ID) s->down = ev->value >= 0;
        } else if (s->slot == 1) {
            if (ev->code == ABS_MT_POSITION_X) s->rx2 = ev->value;
            else if (ev->code == ABS_MT_POSITION_Y) s->ry2 = ev->value;
            else if (ev->code == ABS_MT_TRACKING_ID) s->down2 = ev->value >= 0;
        }
    }
    if (ev->type != EV_SYN || ev->code != SYN_REPORT) return;
    struct touch_sample next = {clamp(s->ry, 711), clamp(399 - s->rx, 399), s->down};
    if (next.x == s->last.x && next.y == s->last.y && next.down == s->last.down) return;
    if (s->count == TOUCH_QUEUE_SIZE) {
        s->count = 0;
        s->overflow = 1;
    }
    s->queue[(s->head + s->count++) % TOUCH_QUEUE_SIZE] = next;
    s->last = next;
}

int touch_state_pop(struct touch_state *s, struct touch_sample *out)
{
    if (!s->count) return 0;
    *out = s->queue[s->head];
    s->head = (s->head + 1) % TOUCH_QUEUE_SIZE;
    s->count--;
    return 1;
}
