// Host tests for main/idle_policy.h: 30 s idle screen-off, hold keeps awake, wake key swallowed.
#include <assert.h>

#include "idle_policy.h"

enum { UP = 0, DOWN = 1, OK = 2 };

int main(void) {
    idle_policy_t p;
    idle_init(&p, 0, 1000);
    assert(p.timeout_ms == IDLE_DEFAULT_TIMEOUT_MS);
    assert(idle_remaining_ms(&p, 1000) == 30000);

    // No input for just under 30 s: still awake; at 30 s: sleep exactly once.
    assert(!idle_should_sleep(&p, 30999));
    assert(idle_remaining_ms(&p, 30999) == 1);
    assert(idle_should_sleep(&p, 31000));
    assert(p.asleep);
    assert(!idle_should_sleep(&p, 40000));

    // While asleep only a press wakes; the wake key's click/long/release are swallowed.
    assert(idle_on_key(&p, DOWN, false, true, 41000) == IDLE_SWALLOW);
    assert(p.asleep);
    assert(idle_on_key(&p, OK, true, false, 42000) == IDLE_WAKE);
    assert(!p.asleep);
    assert(idle_on_key(&p, OK, false, false, 42100) == IDLE_SWALLOW);   // long press
    assert(idle_on_key(&p, OK, false, true, 42200) == IDLE_SWALLOW);    // release
    assert(idle_on_key(&p, OK, true, false, 43000) == IDLE_PASS);       // next press acts
    assert(idle_on_key(&p, OK, false, true, 43100) == IDLE_PASS);

    // Other keys during the swallowed press still pass.
    idle_init(&p, 30000, 0);
    idle_should_sleep(&p, 30000);
    assert(idle_on_key(&p, UP, true, false, 30500) == IDLE_WAKE);
    assert(idle_on_key(&p, DOWN, true, false, 30600) == IDLE_PASS);

    // Holding the trigger (full-auto) never times out; timer restarts on release.
    idle_init(&p, 30000, 0);
    assert(idle_on_key(&p, OK, true, false, 1000) == IDLE_PASS);
    assert(!idle_should_sleep(&p, 60000));
    assert(!idle_should_sleep(&p, 120000));
    assert(idle_remaining_ms(&p, 120000) == 30000);
    idle_on_key(&p, OK, false, true, 120000);
    assert(!idle_should_sleep(&p, 149999));
    assert(idle_should_sleep(&p, 150000));

    // Deep sleep: only after the screen is off and the total idle time reaches deep_ms.
    idle_init(&p, 30000, 0);
    idle_set_deep(&p, 150000);
    assert(!idle_should_deep_sleep(&p, 200000));          // screen not off yet (no tick)
    assert(idle_should_sleep(&p, 30000));
    assert(idle_remaining_ms(&p, 30000) == 120000);      // wait budget while screen is off
    assert(!idle_should_deep_sleep(&p, 149999));
    assert(idle_should_deep_sleep(&p, 150000));
    // A key press while the screen is off wakes it and cancels the deep-sleep countdown.
    assert(idle_on_key(&p, DOWN, true, false, 100000) == IDLE_WAKE);
    assert(!idle_should_deep_sleep(&p, 200000));
    // Deep threshold below the screen-off threshold is pushed after it; 0 disables.
    idle_init(&p, 30000, 0);
    idle_set_deep(&p, 1000);
    assert(p.deep_ms == 30001);
    idle_set_deep(&p, 0);
    idle_should_sleep(&p, 30000);
    assert(!idle_should_deep_sleep(&p, 10000000));
    assert(idle_remaining_ms(&p, 40000) == 30000);

    // Activity resets the countdown; tick counter wrap-around is handled.
    idle_init(&p, 30000, 0xFFFFF000u);
    assert(!idle_should_sleep(&p, 0x00001000u));         // 8 s across the wrap
    assert(idle_should_sleep(&p, 0xFFFFF000u + 30000u));
    return 0;
}
