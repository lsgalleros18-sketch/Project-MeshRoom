#include "mesh_node.h"

#include <string.h>

void mesh_node_init(mesh_node_t *node, uint16_t self, uint32_t nonce_prefix,
                    const mesh_crypto_key_t *key, mesh_dedup_entry_t *entries,
                    size_t capacity)
{
    if (node == NULL) return;
    node->self = self;
    node->nonce_prefix = nonce_prefix;
    node->key = key;
    mesh_neighbour_init(&node->neighbour_table);
    mesh_dedup_init(&node->dedup, entries, capacity);
    mesh_replay_init(&node->replay);
}

bool mesh_node_seal(const mesh_crypto_key_t *key, const mesh_v3_frame_t *frame,
                    uint8_t *out, size_t capacity, size_t *out_length)
{
    if (frame == NULL || out == NULL || out_length == NULL) return false;
    size_t length = 0;
    if (!mesh_v3_frame_serialize(frame, out, capacity, &length)) return false;
    if (!mesh_crypto_frame_seal(key, out, frame->payload_length)) return false;
    *out_length = (size_t)MESH_V3_FRAME_SIZE(frame->payload_length);
    return true;
}

mesh_node_result_t mesh_node_receive(mesh_node_t *node, uint8_t *frame,
                                             size_t length, uint32_t now_ms,
                                             mesh_v3_frame_t *parsed)
{
    mesh_node_result_t result = {MESH_NODE_MALFORMED, false, false, false, 0};
    if (node == NULL || node->key == NULL || frame == NULL || parsed == NULL) return result;
    if (mesh_v3_frame_parse_wire(frame, length, parsed) != MESH_V3_OK) return result;
    /* A relayed copy of our own frame keeps the original origin but carries
     * the relay's transmitter id; ignore that echo. */
    if (parsed->origin_node == node->self && parsed->tx_node != node->self)
    {
        result.status = MESH_NODE_IGNORED;
        return result;
    }

    /* Authenticate before touching the replay window: a forged frame must not
     * burn a counter and block the genuine one. */
    if (!mesh_crypto_frame_open(node->key, frame, parsed->payload_length))
    {
        result.status = MESH_NODE_UNAUTHENTICATED;
        return result;
    }
    /* A radio does not hear its own transmission. An authenticated frame that
     * names us as the transmitter under another prefix is another device (or
     * an old recording); report it and drop it before delivery or relay. */
    if (parsed->tx_node == node->self)
    {
        result.status = parsed->nonce_prefix == node->nonce_prefix
            ? MESH_NODE_IGNORED : MESH_NODE_ID_CLASH;
        return result;
    }
    memcpy(parsed->payload, &frame[MESH_V3_OFF_PAYLOAD], parsed->payload_length);
    /* Content is only readable now; a frame that fails this is not deliverable. */
    mesh_data_view_t view;
    uint16_t ack_node = 0;
    uint64_t ack_seq = 0;
    if (parsed->type == MESH_TYPE_DATA &&
        !mesh_v3_payload_decode(parsed->payload, parsed->payload_length, &view)) return result;
    if (parsed->type == MESH_TYPE_ACK &&
        !mesh_v3_ack_decode(parsed->payload, parsed->payload_length, &ack_node, &ack_seq)) return result;

    /* Neighbour RSSI belongs to the radio backend, which is the only place
     * that knows it; observing 0 dBm here dragged every reading to full bars. */

    if (mesh_replay_observe(&node->replay, parsed->tx_node, parsed->nonce_prefix, parsed->nonce_counter) != MESH_REPLAY_ACCEPT)
    {
        result.status = MESH_NODE_REPLAY;
        return result;
    }

    mesh_relay_decision_t relay = mesh_relay_decide(parsed, node->self);
    bool fresh = mesh_dedup_observe(&node->dedup, parsed->origin_node, parsed->origin_seq, now_ms);
    result.status = fresh ? MESH_NODE_ACCEPTED : MESH_NODE_DUPLICATE;
    result.deliver = relay.deliver && fresh;
    result.acknowledge = relay.deliver && parsed->type == MESH_TYPE_DATA &&
                         parsed->destination_node == node->self;
    result.relay = relay.forward && fresh;
    if (result.relay) result.delay_ms = mesh_relay_delay_ms(parsed);
    return result;
}
