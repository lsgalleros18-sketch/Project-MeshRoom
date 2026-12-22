#include "messaging/retry.h"

#include <stdio.h>
#include <string.h>

#include "app_state.h"
#include "esp_timer.h"
#include "mesh_node.h"
#include "persistence/counter_store.h"
#include "persistence/outbox_store.h"

/* ============================================================
 * ACK DEADLINE HANDLING
 *
 * A direct message that is never acknowledged must not keep its pending slot.
 * Expiry either re-queues the stored packet or fails it and frees the slot, so
 * the pending table cannot fill up permanently.
 * ============================================================ */

void mesh_expire_pending(void)
{
    mesh_expire_result_t expired[MESH_PENDING_CAPACITY];
    uint32_t failed_handles[MESH_PENDING_CAPACITY];
    size_t failed_count = 0;
    size_t count;
    uint64_t now_ms = (uint64_t)(esp_timer_get_time() / 1000);

    bool outbox_changed = false;
    xSemaphoreTake(s_manager_mutex, portMAX_DELAY);
    count = mesh_manager_expire(&s_message_manager, now_ms, expired, MESH_PENDING_CAPACITY);

    for (size_t i = 0; i < count; ++i) {
        if (!expired[i].retry) {
            unsigned replay = 0;
            if (replay_find((uint32_t)expired[i].origin_seq, &replay)) {
                /* The peer never acknowledged this replay: count it against the
                 * entry's budget instead of treating it as delivered. */
                uint16_t node = 0;
                uint32_t id = 0;
                (void)replay_take(replay, &node, &id);
                outbox_changed = true;
                if (outbox_backoff(node, id, (uint32_t)now_ms))
                    printf("[OUTBOX] Gave up on message %u to node %u after %u replays\n",
                           (unsigned)id, (unsigned)node, (unsigned)MESH_OUTBOX_MAX_REPLAYS);
                else
                    printf("[OUTBOX] Replay to node %u went unacknowledged; backing off\n",
                           (unsigned)node);
                outbox_note_count();
                mesh_manager_release(&s_message_manager, expired[i].slot);
                continue;
            }
            if (expired[i].payload_length &&
                outbox_add(node_number(expired[i].destination),
                           (uint32_t)expired[i].origin_seq, expired[i].payload,
                           expired[i].payload_length, (uint32_t)now_ms)) {
                outbox_note_count();
                outbox_changed = true;   /* NVS write deferred: no I/O under this mutex */
            } else {
                printf("[OUTBOX] Queue full; message ID %u to %s dropped\n",
                       (unsigned)expired[i].message_id, expired[i].destination);
            }
            printf("[TX] Gave up on message ID %u to %s after %u attempts\n",
                   (unsigned)expired[i].message_id, expired[i].destination,
                   (unsigned)MESH_MAX_TX_ATTEMPTS);
            if (expired[i].local_handle) failed_handles[failed_count++] = expired[i].local_handle;
            mesh_manager_release(&s_message_manager, expired[i].slot);
            continue;
        }

        uint64_t nonce = next_nonce();
        if (!nonce) {
            mesh_manager_defer(&s_message_manager, expired[i].slot, now_ms);
            continue;
        }
        mesh_v3_frame_t frame = {
            .type = MESH_TYPE_DATA,
            .destination_node = (uint16_t)node_number(expired[i].destination),
            .origin_node = s_self_node,
            .origin_seq = expired[i].origin_seq,
            .origin_hop_limit = MESH_V3_MAX_HOP_LIMIT,
            .remaining_hops = MESH_V3_MAX_HOP_LIMIT,
            .tx_node = s_self_node,
            .nonce_prefix = s_nonce_prefix,
            .nonce_counter = nonce,
            .payload_length = expired[i].payload_length
        };
        memcpy(frame.payload, expired[i].payload, expired[i].payload_length);

        /* Same sequence and local handle: the retry must not create a new
         * history record, so the web layer is not asked to reserve again. */
        tx_handle_t handle = 0;
        tx_frame_t *item = tx_pool_alloc(&handle);
        size_t length = 0;
        if (!item || !mesh_node_seal(&s_key, &frame, item->bytes, sizeof item->bytes, &length)) {
            if (item) tx_pool_free(handle);
            printf("[TX] Retry rebuild failed for message ID %u\n", (unsigned)expired[i].message_id);
            mesh_manager_defer(&s_message_manager, expired[i].slot, now_ms);
            continue;
        }
        item->message_id = expired[i].message_id;
        item->local_handle = expired[i].local_handle;
        item->type = MESH_TYPE_DATA;
        item->awaiting_ack = true;
        item->length = (uint16_t)length;

        if (xQueueSend(s_data_queue, &handle, 0) != pdTRUE) {
            tx_pool_free(handle);
            /* Keep the slot occupied and retry after another full window. */
            mesh_manager_defer(&s_message_manager, expired[i].slot, now_ms);
            continue;
        }
        printf("[TX] Retrying message ID %u to %s (attempt %u of %u)\n",
               (unsigned)expired[i].message_id, expired[i].destination,
               (unsigned)s_message_manager.pending[expired[i].slot].retry_count,
               (unsigned)MESH_MAX_TX_ATTEMPTS);
    }

    xSemaphoreGive(s_manager_mutex);

    /* NVS and web I/O happen after the manager mutex is released. */
    if (outbox_changed) outbox_save();
    mesh_web_set_waiting_retry(s_waiting_retry);
    for (size_t i = 0; i < failed_count; ++i) mesh_web_tx_result(failed_handles[i], false, false);
}
