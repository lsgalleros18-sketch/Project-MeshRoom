#include "protocol/relay.h"

#include "app_state.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "mesh_node.h"
#include "mesh_relay.h"
#include "messaging/tx_pool.h"
#include "persistence/counter_store.h"

/* The frames queued for relay, so a copy that another node already carried can
 * be cancelled. Only the radio task calls in here, so no lock is needed. */
#define RELAY_TRACK_SLOTS 8

static struct {
    bool used;
    uint16_t origin_node;
    uint32_t origin_seq;
    tx_handle_t handle;
} s_tracked[RELAY_TRACK_SLOTS];

static void track_relay(tx_handle_t handle, const mesh_v3_frame_t *frame)
{
    unsigned free_slot = RELAY_TRACK_SLOTS;
    for (unsigned i = 0; i < RELAY_TRACK_SLOTS; ++i) {
        if (s_tracked[i].used && s_tracked[i].origin_node == frame->origin_node &&
            s_tracked[i].origin_seq == (uint32_t)frame->origin_seq) {
            s_tracked[i].handle = handle;
            return;
        }
        if (!s_tracked[i].used && free_slot == RELAY_TRACK_SLOTS) free_slot = i;
    }
    if (free_slot == RELAY_TRACK_SLOTS) free_slot = 0; /* oldest is not tracked */
    s_tracked[free_slot].used = true;
    s_tracked[free_slot].origin_node = frame->origin_node;
    s_tracked[free_slot].origin_seq = (uint32_t)frame->origin_seq;
    s_tracked[free_slot].handle = handle;
}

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
    item->relay = true;
    item->origin_node = frame->origin_node;
    item->origin_seq = (uint32_t)frame->origin_seq;
    /* The frame-seeded delay keeps the order; the random part spreads relays
     * that share it, so one of them goes out before the rest hear it and
     * cancel. */
    item->due_ms = (uint64_t)(esp_timer_get_time() / 1000) + delay_ms +
                   mesh_relay_jitter_ms(esp_random());
    if (xQueueSend(s_relay_queue, &handle, 0) != pdTRUE) {
        tx_pool_free(handle);
        ++s_relay_drops;
        return false;
    }
    track_relay(handle, frame);
    return true;
}

void relay_cancel(uint16_t origin_node, uint32_t origin_seq)
{
    for (unsigned i = 0; i < RELAY_TRACK_SLOTS; ++i) {
        if (!s_tracked[i].used || s_tracked[i].origin_node != origin_node ||
            s_tracked[i].origin_seq != origin_seq) continue;
        tx_frame_t *item = tx_pool_get(s_tracked[i].handle);
        /* The pool clears the flag when it hands the slot out again, so a
         * recycled slot is never cancelled by mistake. */
        if (item && item->relay) item->cancelled = true;
        s_tracked[i].used = false;
    }
}
