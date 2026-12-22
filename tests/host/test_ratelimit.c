#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "mesh_ratelimit.h"

int main(void)
{
    mesh_rl_t rl;
    uint32_t retry = 0;

    /* Per station: burst 2, then one per 5 s. */
    memset(&rl, 0, sizeof rl);
    assert(mesh_rl_allow(&rl, 1, 0, &retry));
    assert(mesh_rl_allow(&rl, 1, 0, &retry));
    assert(!mesh_rl_allow(&rl, 1, 0, &retry) && retry == 5000);
    assert(!mesh_rl_allow(&rl, 1, 4000, &retry) && retry == 1000);
    assert(mesh_rl_allow(&rl, 1, 5000, &retry));

    /* Another station keeps its own burst. */
    memset(&rl, 0, sizeof rl);
    assert(mesh_rl_allow(&rl, 2, 0, &retry) && mesh_rl_allow(&rl, 2, 0, &retry));
    assert(!mesh_rl_allow(&rl, 2, 0, &retry) && retry == 5000);
    assert(mesh_rl_allow(&rl, 3, 0, &retry));
    assert(mesh_rl_allow(&rl, 2, 5000, &retry));

    /* Node-wide: three posts at once across stations, then 1 per 5 s. */
    memset(&rl, 0, sizeof rl);
    assert(mesh_rl_allow(&rl, 10, 0, &retry) && mesh_rl_allow(&rl, 11, 0, &retry) &&
           mesh_rl_allow(&rl, 12, 0, &retry));
    assert(!mesh_rl_allow(&rl, 13, 0, &retry) && retry == 5000);
    assert(!mesh_rl_allow(&rl, 10, 2500, &retry) && retry == 2500);
    assert(mesh_rl_allow(&rl, 13, 5000, &retry));

    /* Idle time never banks more than the burst. */
    memset(&rl, 0, sizeof rl);
    assert(mesh_rl_allow(&rl, 5, 100000, &retry) && mesh_rl_allow(&rl, 5, 100000, &retry));
    assert(!mesh_rl_allow(&rl, 5, 100000, &retry));

    /* Monotonic clock wrap. */
    memset(&rl, 0, sizeof rl);
    uint32_t t = 0xFFFFFF00u;
    assert(mesh_rl_allow(&rl, 7, t, &retry) && mesh_rl_allow(&rl, 7, t, &retry));
    assert(!mesh_rl_allow(&rl, 7, t, &retry));
    t += 4000u;
    assert(!mesh_rl_allow(&rl, 7, t, &retry) && retry == 1000);
    t += 1000u;
    assert(mesh_rl_allow(&rl, 7, t, &retry));

    /* Two limiter instances keep separate allowances: the rename route must not
     * spend the chat budget, and vice versa. */
    {
        mesh_rl_t chat = {0}, rename_ = {0};
        assert(mesh_rl_allow(&chat, 7, 0, &retry));
        assert(mesh_rl_allow(&rename_, 7, 0, &retry));
    }

    puts("rate limit: all checks passed");
    return 0;
}
