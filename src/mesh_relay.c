#include "mesh_relay.h"

mesh_relay_decision_t mesh_relay_decide(const mesh_v3_frame_t *frame, uint16_t self)
{
    if (frame == NULL) return (mesh_relay_decision_t){false, false};
    bool deliver = frame->destination_node == 0 || frame->destination_node == self;
    bool forward = frame->destination_node != self && frame->origin_node != self &&
                   frame->remaining_hops > 1;
    return (mesh_relay_decision_t){deliver, forward};
}

bool mesh_relay_forward(mesh_v3_frame_t *frame, uint16_t self)
{
    if (frame == NULL || frame->remaining_hops <= 1) return false;
    frame->remaining_hops--;
    frame->tx_node = self;
    return true;
}

uint32_t mesh_relay_delay_ms(const mesh_v3_frame_t *frame)
{
    if (frame == NULL) return 0;
    uint32_t h = (uint32_t)frame->origin_seq ^ (uint32_t)(frame->origin_seq >> 32) * 2654435761u;
    h ^= (uint32_t)frame->origin_node << 16;
    h ^= (uint32_t)frame->remaining_hops << 8;
    /* Spread relays over 50-300 ms so a flood does not collide on one slot. */
    return 50u + h % 251u;
}

uint32_t mesh_relay_jitter_ms(uint32_t random)
{
    return random % MESH_RELAY_JITTER_MS;
}
