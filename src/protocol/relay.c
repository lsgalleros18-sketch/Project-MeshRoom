#include "protocol/relay.h"

#include "app_state.h"
#include "esp_timer.h"
#include "mesh_node.h"
#include "mesh_relay.h"
#include "persistence/counter_store.h"

bool enqueue_relay(mesh_v3_frame_t *frame, uint32_t delay_ms)
{
    uint64_t nonce = next_nonce();
    if (!nonce || !mesh_relay_forward(frame, s_self_node)) return false;
    frame->nonce_prefix = s_nonce_prefix;
    frame->nonce_counter = nonce;
    tx_handle_t handle = 0;
    tx_frame_t *item = tx_pool_alloc(&handle);
    if (!item) { ++s_relay_drops; return false; }
    size_t length = 0;
    if (!mesh_node_seal(&s_key, frame, item->bytes, sizeof item->bytes, &length)) {
        tx_pool_free(handle);
        return false;
    }
    item->type = frame->type;
    item->length = (uint16_t)length;
    item->due_ms = (uint64_t)(esp_timer_get_time() / 1000) + delay_ms;
    if (xQueueSend(s_relay_queue, &handle, 0) != pdTRUE) { tx_pool_free(handle); ++s_relay_drops; return false; }
    return true;
}
