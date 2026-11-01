#include "state.h"

static void wake_if_allowed(struct secondary_state *s, uint64_t now_ms)
{
    if (s->enabled && s->primary_awake && !s->covered) {
        s->lit = 1;
        s->last_activity_ms = now_ms;
    }
}

void secondary_init(struct secondary_state *s, int enabled, unsigned timeout_seconds,
                    int primary_awake, uint64_t now_ms)
{
    s->enabled = !!enabled;
    s->timeout_seconds = timeout_seconds;
    s->primary_awake = !!primary_awake;
    s->covered = 0;
    s->lit = 0;
    s->last_activity_ms = now_ms;
    wake_if_allowed(s, now_ms);
}

void secondary_configure(struct secondary_state *s, int enabled, unsigned timeout_seconds,
                         uint64_t now_ms)
{
    int was_enabled = s->enabled;
    unsigned old_timeout = s->timeout_seconds;
    s->enabled = !!enabled;
    s->timeout_seconds = timeout_seconds;
    if (!s->enabled) s->lit = 0;
    else if (!was_enabled || old_timeout != timeout_seconds) wake_if_allowed(s, now_ms);
    secondary_tick(s, now_ms);
}

void secondary_primary(struct secondary_state *s, int awake, uint64_t now_ms)
{
    int was_awake = s->primary_awake;
    s->primary_awake = !!awake;
    if (!s->primary_awake && was_awake) s->lit = 0;
    else if (s->primary_awake && !was_awake) wake_if_allowed(s, now_ms);
}

void secondary_touch(struct secondary_state *s, uint64_t now_ms)
{
    /* A deliberate touch can wake only the secondary even when QS turned the
     * primary off. Subsequent polling of the unchanged primary must not undo it. */
    if (s->enabled && !s->covered) {
        s->lit = 1;
        s->last_activity_ms = now_ms;
    }
}

void secondary_cover(struct secondary_state *s, int covered, uint64_t now_ms)
{
    int was_covered = s->covered;
    s->covered = !!covered;
    if (s->covered) s->lit = 0;
    else if (was_covered) wake_if_allowed(s, now_ms);
}

void secondary_tick(struct secondary_state *s, uint64_t now_ms)
{
    if (!s->enabled || s->covered) {
        s->lit = 0;
        return;
    }
    if (s->lit && s->timeout_seconds && now_ms >= s->last_activity_ms &&
        now_ms - s->last_activity_ms >= (uint64_t)s->timeout_seconds * 1000)
        s->lit = 0;
}
