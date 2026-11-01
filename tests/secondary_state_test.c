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
    secondary_configure(&s, 1, 15, 31001);
    assert(s.lit); /* changing the timeout wakes an enabled screen */
    secondary_tick(&s, 46001);
    assert(!s.lit);
    secondary_touch(&s, 47000);
    assert(s.lit);
    secondary_primary(&s, 0, 47100);
    assert(!s.lit);
    secondary_touch(&s, 47200);
    assert(s.lit); /* small screen wakes independently while primary is off */
    secondary_primary(&s, 0, 48000); /* repeated polling must not turn it off */
    secondary_tick(&s, 62199);
    assert(s.lit);
    secondary_tick(&s, 62200);
    assert(!s.lit); /* independent wake still times out */
    secondary_primary(&s, 1, 62300);
    assert(s.lit);
    secondary_cover(&s, 1, 62400);
    assert(!s.lit);
    secondary_touch(&s, 62500);
    assert(!s.lit);
    secondary_cover(&s, 0, 62600);
    assert(s.lit);
    secondary_configure(&s, 1, 0, 62700);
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
