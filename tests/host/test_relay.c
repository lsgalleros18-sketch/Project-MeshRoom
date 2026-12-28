#include "mesh_relay.h"

#include <assert.h>
#include <stdbool.h>

int main(void)
{
    mesh_v3_frame_t frame = { .type = MESH_TYPE_DATA, .flags = MESH_V3_FLAG_BROADCAST,
        .destination_node = 0, .origin_node = 1, .origin_seq = 5,
        .origin_hop_limit = 4, .remaining_hops = 4, .tx_node = 1 };

    /* A broadcast from another node is shown here and passed on. */
    mesh_relay_decision_t decision = mesh_relay_decide(&frame, 2);
    assert(decision.deliver && decision.forward);
    assert(mesh_relay_forward(&frame, 2));
    assert(frame.remaining_hops == 3 && frame.tx_node == 2);
    assert(frame.origin_node == 1 && frame.origin_seq == 5);

    /* The last hop displays but must not forward; it cannot forward twice. */
    frame.remaining_hops = 1;
    decision = mesh_relay_decide(&frame, 3);
    assert(decision.deliver && !decision.forward);
    assert(!mesh_relay_forward(&frame, 3));
    assert(frame.remaining_hops == 1 && frame.tx_node == 2);

    /* A frame addressed to this node is never forwarded. */
    frame.remaining_hops = 4;
    frame.destination_node = 3;
    decision = mesh_relay_decide(&frame, 3);
    assert(decision.deliver && !decision.forward);
    /* Addressed elsewhere with hops left: forward only. */
    decision = mesh_relay_decide(&frame, 2);
    assert(!decision.deliver && decision.forward);

    /* A node never relays its own frame. */
    frame.origin_node = 2;
    decision = mesh_relay_decide(&frame, 2);
    assert(!decision.forward);

    /* Relay delay is deterministic and bounded. */
    uint32_t a = mesh_relay_delay_ms(&frame);
    uint32_t b = mesh_relay_delay_ms(&frame);
    assert(a == b && a >= 50 && a <= 300);

    assert(!mesh_relay_decide(NULL, 1).deliver);
    assert(mesh_relay_delay_ms(NULL) == 0);

    /* Two relays of the same frame must not pick the same send time: the seeded
     * base matches, the random spread must not. */
    uint32_t base = mesh_relay_delay_ms(&frame);
    assert(base + mesh_relay_jitter_ms(0) != base + mesh_relay_jitter_ms(1));
    assert(mesh_relay_jitter_ms(7) == 7);
    assert(mesh_relay_jitter_ms(MESH_RELAY_JITTER_MS + 3) == 3);
    assert(mesh_relay_jitter_ms(UINT32_MAX) < MESH_RELAY_JITTER_MS);
    return 0;
}
