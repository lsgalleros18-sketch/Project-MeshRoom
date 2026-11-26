#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "mesh_airtime.h"

int main(void)
{
    mesh_airtime_t airtime;
    uint32_t wait = 0;

    /* First allow at t=0 with fresh budget fails. */
    mesh_airtime_init(&airtime, 0);
    assert(!mesh_airtime_allow(&airtime, false, 1, 0, &wait));
    assert(wait > 0);

    /* After one earn interval, 1 credit earned; allow(1 ms) succeeds. */
    wait = 0;
    assert(mesh_airtime_allow(&airtime, false, 1, MESH_AIRTIME_USER_EARN_MS, &wait));
    assert(wait == 0);
    /* Credit consumed; reset and wait another interval for second credit. */
    wait = 0;
    mesh_airtime_init(&airtime, 0);
    assert(!mesh_airtime_allow(&airtime, false, 1, 0, &wait));
    assert(wait > 0);
    wait = 0;
    assert(mesh_airtime_allow(&airtime, false, 1, 2 * MESH_AIRTIME_USER_EARN_MS, &wait));
    assert(wait == 0);

    /* Hourly totals: 1 % of 3.6 Mms = 36000 ms, split 75/25 user/control. */
    mesh_airtime_init(&airtime, 0);
    uint32_t user_ms = 0;
    for (uint32_t now = 0; now < 3600000u; now += MESH_AIRTIME_USER_EARN_MS)
    {
        while (mesh_airtime_allow(&airtime, false, 10, now, &wait)) user_ms += 10;
    }
    assert(user_ms >= 26000u && user_ms <= 27000u);
    mesh_airtime_init(&airtime, 0);
    uint32_t control_ms = 0;
    for (uint32_t now = 0; now < 3600000u; now += MESH_AIRTIME_CONTROL_EARN_MS)
    {
        while (mesh_airtime_allow(&airtime, true, 10, now, &wait)) control_ms += 10;
    }
    assert(control_ms >= 8900u && control_ms <= 9000u);
    assert(user_ms + control_ms <= MESH_AIRTIME_TOTAL_MS_PER_HOUR);

    /* Monotonic clock wrap keeps the refill arithmetic intact. */
    mesh_airtime_init(&airtime, 0xFFFFFF00u);
    assert(mesh_airtime_allow(&airtime, false, 10, 0xFFFFFF00u + 1340u, &wait));

    /* Time on air grows with payload and is plausible for SF7/BW125. */
    assert(mesh_airtime_estimate_ms(0) >= 20u && mesh_airtime_estimate_ms(0) <= 30u);
    assert(mesh_airtime_estimate_ms(200) > mesh_airtime_estimate_ms(50));
    assert(mesh_airtime_estimate_ms(255) <= 400u);

    /* Backoff is bounded and deterministic. */
    for (uint32_t seed = 0; seed < 1000; ++seed)
        assert(mesh_airtime_backoff_ms(seed) <= MESH_BACKOFF_MAX_MS);
    assert(mesh_airtime_backoff_ms(0) == 0);
    assert(mesh_airtime_backoff_ms(7) == 7);
    assert(mesh_airtime_backoff_ms(MESH_BACKOFF_MAX_MS + 1) == 0);

    puts("airtime: all checks passed");
    return 0;
}