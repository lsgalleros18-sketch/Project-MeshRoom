#include "messaging/ack.h"

#include <stdio.h>

#include "app_state.h"
#include "esp_timer.h"
#include "mesh_node.h"
#include "persistence/counter_store.h"
#include "persistence/outbox_store.h"

bool queue_ack(uint16_t origin_node, uint64_t origin_seq)
{
    uint64_t seq = next_seq();
    uint64_t nonce = seq ? next_nonce() : 0;
    if (!seq || !nonce) return false;
    mesh_v3_frame_t frame = { .type = MESH_TYPE_ACK, .destination_node = origin_node,
        .origin_node = s_self_node, .origin_seq = seq,
        .origin_hop_limit = MESH_V3_MAX_HOP_LIMIT, .remaining_hops = MESH_V3_MAX_HOP_LIMIT,
        .tx_node = s_self_node, .nonce_prefix = s_nonce_prefix, .nonce_counter = nonce,
        .payload_length = MESH_V3_ACK_PAYLOAD_SIZE };
    if (!mesh_v3_ack_encode(origin_node, origin_seq, frame.payload)) return false;
    tx_handle_t handle = 0;
    tx_frame_t *item = tx_pool_alloc(&handle);
    size_t length = 0;
    if (!item || !mesh_node_seal(&s_key, &frame, item->bytes, sizeof item->bytes, &length)) {
        if (item) tx_pool_free(handle);
        return false;
    }
    item->message_id = (uint32_t)seq;
    item->type = MESH_TYPE_ACK;
    item->length = (uint16_t)length;
    if (xQueueSend(s_ack_queue, &handle, 0) != pdTRUE) { tx_pool_free(handle); ++s_ack_queue_overflows; printf("[ACK] Queue full; ACK dropped (%u total)\n", (unsigned)s_ack_queue_overflows); return false; }
    printf("[ACK] Queued for %u\n", (unsigned)origin_node);
    return true;
}

static void mesh_on_ack(uint32_t origin_seq_low, uint16_t from)
{
    char from_id[6]; node_string(from, from_id);
    xSemaphoreTake(s_manager_mutex, portMAX_DELAY);
    uint32_t local_handle = 0;
    bool matched = mesh_manager_acknowledge(&s_message_manager, origin_seq_low, from_id, &local_handle);
    xSemaphoreGive(s_manager_mutex);
    if (matched) {
        if (local_handle) mesh_web_delivered(local_handle);
        printf("[ACK] Received from %u; seq %u; delivery confirmed\n", (unsigned)from, (unsigned)origin_seq_low);
        /* A confirmed replay is the one case where the queued entry is done. */
        unsigned replay = 0;
        if (replay_find(origin_seq_low, &replay)) {
            uint16_t node = 0;
            uint32_t id = 0;
            if (replay_take(replay, &node, &id) && outbox_drop(node, id)) {
                outbox_note_count();
                outbox_save();
                printf("[OUTBOX] Replay to node %u confirmed; queue entry cleared\n",
                       (unsigned)node);
            }
        }
    }
}

void handle_ack_frame(const mesh_v3_frame_t *frame)
{
    uint16_t origin_node = 0; uint64_t origin_seq = 0;
    if (mesh_v3_ack_decode(frame->payload, frame->payload_length, &origin_node, &origin_seq) &&
        origin_node == s_self_node)
        mesh_on_ack((uint32_t)origin_seq, frame->origin_node);
}

void mesh_on_tx_done(uint32_t id)
{
    xSemaphoreTake(s_manager_mutex, portMAX_DELAY);
    mesh_manager_tx_done(&s_message_manager, id, (uint64_t)(esp_timer_get_time() / 1000));
    xSemaphoreGive(s_manager_mutex);
}

void mesh_on_tx_failed(uint32_t id)
{
    xSemaphoreTake(s_manager_mutex, portMAX_DELAY);
    mesh_manager_tx_failed(&s_message_manager, id);
    xSemaphoreGive(s_manager_mutex);
}
