#include "state.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    struct secondary_state s;
    secondary_init(&s, 0, 30, 1, 100);
    assert(!s.lit);
    secondary_touch(&s, 200);
    assert(!s.lit); /* disabled cannot be woken by touching */
    secondary_configure(&s, 1, 30, 1000);
    assert(s.lit);
    secondary_tick(&s, 30999);
    assert(s.lit);
    secondary_tick(&s, 31000);
    assert(!s.lit);
    secondary_touch(&s, 32000);
    assert(s.lit);
    secondary_primary(&s, 0, 32100);
    assert(!s.lit);
    secondary_touch(&s, 32200);
    assert(!s.lit); /* QS off cannot be overridden by the secondary touch */
    secondary_primary(&s, 1, 32300);
    assert(s.lit);
    secondary_cover(&s, 1, 32400);
    assert(!s.lit);
    secondary_touch(&s, 32500);
    assert(!s.lit);
    secondary_cover(&s, 0, 32600);
    assert(s.lit);
    secondary_configure(&s, 1, 0, 32700);
    secondary_tick(&s, 99999999);
    assert(s.lit); /* zero timeout means never */
    secondary_configure(&s, 0, 0, 99999999);
    assert(!s.lit);
    secondary_primary(&s, 0, 100000000);
    secondary_primary(&s, 1, 100000001);
    assert(!s.lit);
    secondary_configure(&s, 1, 1, 100000002);
    secondary_tick(&s, 1); /* monotonic clock discontinuity cannot underflow */
    assert(s.lit);
    secondary_tick(&s, 100001002);
    assert(!s.lit);
    puts("secondary state tests passed");
    return 0;
}
