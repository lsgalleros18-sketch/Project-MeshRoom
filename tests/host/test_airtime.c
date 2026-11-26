#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "mesh_airtime.h"

static uint32_t drain(mesh_airtime_t *airtime, mesh_airtime_class_t kind,
                      uint32_t now_ms, uint32_t slice_ms)
{
    uint32_t spent = 0;
    uint32_t wait = 0;
    while (mesh_airtime_allow(airtime, kind, slice_ms, now_ms, &wait)) spent += slice_ms;
    return spent;
}

int main(void)
{
    mesh_airtime_t airtime;
    uint32_t wait = 0;

    /* First allow at t=0 with fresh budget fails. */
    mesh_airtime_init(&airtime, 0);
    assert(!mesh_airtime_allow(&airtime, MESH_AIRTIME_USER, 1, 0, &wait));
    assert(wait > 0);

    /* After one earn interval, 1 credit earned; allow(1 ms) succeeds. */
    wait = 0;
    assert(mesh_airtime_allow(&airtime, MESH_AIRTIME_USER, 1, MESH_AIRTIME_USER_EARN_MS, &wait));
    assert(wait == 0);

    /* Hourly totals: 1 % of 3.6 Mms = 36000 ms, user 75 %, control 25 %
     * split into relays/HELLOs and the ACK reserve. */
    mesh_airtime_init(&airtime, 0);
    uint32_t user_ms = 0;
    for (uint32_t now = 0; now < 3600000u; now += MESH_AIRTIME_USER_EARN_MS)
        user_ms += drain(&airtime, MESH_AIRTIME_USER, now, 10);
    assert(user_ms >= 26000u && user_ms <= 27000u);

    mesh_airtime_init(&airtime, 0);
    uint32_t control_ms = 0;
    for (uint32_t now = 0; now < 3600000u; now += MESH_AIRTIME_CONTROL_EARN_MS)
        control_ms += drain(&airtime, MESH_AIRTIME_CONTROL, now, 10);
    assert(control_ms >= 5900u && control_ms <= 6000u);

    mesh_airtime_init(&airtime, 0);
    uint32_t ack_ms = 0;
    for (uint32_t now = 0; now < 3600000u; now += MESH_AIRTIME_ACK_EARN_MS)
        ack_ms += drain(&airtime, MESH_AIRTIME_ACK, now, 10);
    assert(ack_ms >= 2900u && ack_ms <= 3000u);

    assert(user_ms + control_ms + ack_ms <= MESH_AIRTIME_TOTAL_MS_PER_HOUR);
    /* Both control buckets together are the 25 % share. */
    assert(control_ms + ack_ms >= 8900u && control_ms + ack_ms <= 9000u);

    /* Monotonic clock wrap keeps the refill arithmetic intact. */
    mesh_airtime_init(&airtime, 0xFFFFFF00u);
    assert(mesh_airtime_allow(&airtime, MESH_AIRTIME_USER, 10, 0xFFFFFF00u + 1340u, &wait));

    /* The reserve: a forwarding-heavy node cannot starve its own ACKs. A
     * minute of relays spends every control credit as it is earned, yet a
     * 30 ms ACK still fits from the ACK bucket. */
    mesh_airtime_init(&airtime, 0);
    uint32_t now = 0;
    for (; now <= 60000u; now += MESH_AIRTIME_CONTROL_EARN_MS)
        drain(&airtime, MESH_AIRTIME_CONTROL, now, 1);
    wait = 0;
    assert(!mesh_airtime_allow(&airtime, MESH_AIRTIME_CONTROL, 30, now, &wait));
    assert(wait > 0);
    wait = 0;
    assert(mesh_airtime_allow(&airtime, MESH_AIRTIME_ACK, 30, now, &wait));
    assert(wait == 0);

    /* ...and the reserve is bounded: ACKs do not become unlimited airtime. */
    drain(&airtime, MESH_AIRTIME_ACK, now, 1);
    assert(!mesh_airtime_allow(&airtime, MESH_AIRTIME_ACK, 1, now, &wait));

    /* The probe answers without spending: probing twice still leaves the
     * whole credit for the allow() that follows. */
    mesh_airtime_init(&airtime, 0);
    assert(mesh_airtime_wait_ms(&airtime, MESH_AIRTIME_USER, 10, 0) > 0);
    now = MESH_AIRTIME_USER_EARN_MS * 10u;
    assert(mesh_airtime_wait_ms(&airtime, MESH_AIRTIME_USER, 10, now) == 0);
    assert(mesh_airtime_wait_ms(&airtime, MESH_AIRTIME_USER, 10, now) == 0);
    assert(mesh_airtime_allow(&airtime, MESH_AIRTIME_USER, 10, now, &wait));
    assert(mesh_airtime_wait_ms(&airtime, MESH_AIRTIME_USER, 10, now) > 0);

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