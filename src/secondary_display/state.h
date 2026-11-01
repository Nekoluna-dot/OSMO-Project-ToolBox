#ifndef STORYCAM_SECONDARY_STATE_H
#define STORYCAM_SECONDARY_STATE_H

#include <stdint.h>

/* Pure state machine: the caller owns rendering and all hardware access.
 * Use a monotonic millisecond clock, and provide cover events only from a
 * positively identified sensor; ordinary touch is not evidence of coverage. */
struct secondary_state {
    int enabled;
    unsigned timeout_seconds; /* 0 means never */
    int primary_awake;
    int covered;
    int lit;
    uint64_t last_activity_ms;
};

void secondary_init(struct secondary_state *s, int enabled, unsigned timeout_seconds,
                    int primary_awake, uint64_t now_ms);
void secondary_configure(struct secondary_state *s, int enabled, unsigned timeout_seconds,
                         uint64_t now_ms);
void secondary_primary(struct secondary_state *s, int awake, uint64_t now_ms);
void secondary_touch(struct secondary_state *s, uint64_t now_ms);
void secondary_cover(struct secondary_state *s, int covered, uint64_t now_ms);
void secondary_tick(struct secondary_state *s, uint64_t now_ms);

#endif
