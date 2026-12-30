#include "messaging/message_receive.h"

#include <stdio.h>
#include <string.h>

#include "app_state.h"
#include "esp_heap_caps.h"
#include "nvs.h"
#include <stdlib.h>
#include "esp_timer.h"
#include "mesh_node.h"
#include "mesh_web.h"
#include "messaging/ack.h"
#include "messaging/message_send.h"
#include "persistence/mailbox_store.h"
#include "persistence/outbox_store.h"
#include "protocol/protocol_handlers.h"
#include "protocol/relay.h"

static mesh_dedup_entry_t *s_dedup_entries;
static uint32_t s_accepted_count;

/* Replays the manager is still tracking for an ACK: its expiry backs the queued
 * entry off, so a replay that never lands is not dropped as if it arrived. */
#define MESH_REPLAY_HOLD_MS 20000u   /* covers the three ACK windows: 2 + 4 + 8 s */

bool receive_init(void)
{
    size_t dedup_capacity = MESH_DEDUP_LIMIT;
    s_dedup_entries = heap_caps_malloc(dedup_capacity * sizeof(mesh_dedup_entry_t),
                                       MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_dedup_entries) {
        dedup_capacity = 1024;
        s_dedup_entries = heap_caps_malloc(dedup_capacity * sizeof(mesh_dedup_entry_t),
                                           MALLOC_CAP_8BIT);
    }
    if (!s_dedup_entries) return false;
    mesh_node_init(&s_node, s_self_node, &s_key, s_dedup_entries, dedup_capacity);
    /* Restore the persisted replay window so a reboot does not forget the last
     * 64 counters per transmitter; reserved counter blocks already prevent
     * nonce reuse, so this is hardening. */
    {
        nvs_handle_t h;
        if (nvs_open("meshroom", NVS_READONLY, &h) == ESP_OK) {
            size_t sz = 0;
            if (nvs_get_blob(h, "replay_tbl", NULL, &sz) == ESP_OK && sz > 0) {
                uint8_t *buf = malloc(sz);
                if (buf && nvs_get_blob(h, "replay_tbl", buf, &sz) == ESP_OK)
                    (void)mesh_replay_table_load(&s_node.replay, buf, sz);
                free(buf);
            }
            nvs_close(h);
        }
    }
    printf("[READY] Node %u, duplicate cache %u entries\n",
           (unsigned)s_self_node, (unsigned)dedup_capacity);
    return true;
}

static void deliver_message(uint16_t origin, uint16_t destination, mesh_data_view_t *message,
                            uint32_t message_id);

static bool _is_group_addr(const char *to)
{
    return to && to[0] == '#';
}

/* One history entry per received message. All accounts on this node share the
 * log, so a group message is stored and delivered once. */
static void deliver_to_web(uint16_t origin, uint16_t destination, const char *to,
                           const mesh_data_view_t *message, uint32_t message_id)
{
    char source[6], destination_id[6];
    char name[MESH_V3_MAX_NAME_BYTES + 1], text[MESH_V3_MAX_TEXT_BYTES + 1];
    char from[MESH_AUTH_NAME] = "";
    node_string(origin, source);
    if (destination) node_string(destination, destination_id);
    else snprintf(destination_id, sizeof(destination_id), "%s", MESH_BROADCAST_ID);
    memcpy(name, message->name, message->name_length); name[message->name_length] = 0;
    memcpy(text, message->text, message->text_length); text[message->text_length] = 0;
    if (message->from && message->from_length && message->from_length < sizeof from) {
        memcpy(from, message->from, message->from_length);
        from[message->from_length] = 0;
    }
    mesh_web_incoming(source, destination_id, to, from, name, text, message_id);
}

static void _deliver_to_group(const char *to, uint16_t origin, mesh_data_view_t *message,
                              uint32_t message_id)
{
    /* The old fan-out called deliver_message() per account; that found the
     * group address again and recursed until the stack ran out. One delivery
     * per node is both correct and bounded. */
    if (mesh_group_deliveries(to) == 1)
        deliver_to_web(origin, s_self_node, to, message, message_id);
    /* named group `#name` → for now drop silently; membership tables
     * can be added later. A node without the matching NVS entry simply
     * never sees the message. */
}

static void deliver_message(uint16_t origin, uint16_t destination, mesh_data_view_t *message,
                            uint32_t message_id)
{
    char to[MESH_V3_MAX_TO_BYTES + 1] = "";
    if (message->to && message->to_length) {
        memcpy(to, message->to, message->to_length); to[message->to_length] = 0;
    }
    if (_is_group_addr(to)) {
        _deliver_to_group(to, origin, message, message_id);
        return;
    }
    deliver_to_web(origin, destination, to, message, message_id);
}

static bool hold_envelope(uint16_t node, uint32_t message_id, const uint8_t *payload,
                          size_t length)
{
    if (!mesh_hold_add(&s_hold, node, message_id, payload, length,
                       (uint32_t)(esp_timer_get_time() / 1000)))
        return false;
    printf("[RX] Sealed message from node %u held; waiting for its identity record\n",
           (unsigned)node);
    return true;
}

void receive_release_held(uint16_t node)
{
    uint8_t payload[MESH_V3_MAX_PAYLOAD], plaintext[MESH_V3_MAX_PAYLOAD];
    mesh_data_view_t message;
    size_t length = 0;
    uint32_t message_id = 0;
    while (mesh_hold_take(&s_hold, node, (uint32_t)(esp_timer_get_time() / 1000), payload,
                          sizeof payload, &length, &message_id)) {
        if (dm_open_sealed(node, payload, length, &message, plaintext, sizeof plaintext, NULL, 0) == DM_OPENED) {
            /* The normal RX path could not read this envelope, so it never
             * reached the mailbox; do both now with the id the sender used. */
            char account[MESH_V3_MAX_TO_BYTES + 1] = "";
            if (message.to && message.to_length) {
                memcpy(account, message.to, message.to_length);
                account[message.to_length] = 0;
            }
            (void)mailbox_store_add(node, account, message_id, payload, length);
            deliver_message(node, s_self_node, &message, message_id);
            printf("[RX] Delivered a held sealed message from node %u\n", (unsigned)node);
        } else {
            printf("[RX] Held sealed message from node %u still cannot be opened; dropped\n",
                   (unsigned)node);
        }
    }
}

static void handle_data_frame(const mesh_v3_frame_t *frame, int rssi_dbm)
{
    mesh_data_view_t message;
    uint8_t plaintext[MESH_V3_MAX_PAYLOAD];
    dm_open_result_t opened = DM_NOT_SEALED;
    bool readable = mesh_v3_payload_decode(frame->payload, frame->payload_length, &message);
    if (!readable) {
        /* The account is inside the envelope, so nothing from the failed clear
         * decode may be used to choose the key: dm_open_sealed tries them. */
        opened = dm_open_sealed(frame->origin_node, frame->payload, frame->payload_length,
                                &message, plaintext, sizeof plaintext, NULL, 0);
        readable = opened == DM_OPENED;
    }
    /* A private message must arrive sealed; a clear unicast payload is dropped,
     * never shown or stored as plaintext. */
    if (readable && frame->destination_node != 0 && opened != DM_OPENED) {
        printf("[RX] Unsealed private message from node %u dropped\n", (unsigned)frame->origin_node);
        readable = false;
        opened = DM_NOT_SEALED;
    }
    if (readable) {
        snprintf(s_last_rx_msg, sizeof(s_last_rx_msg), "%u: %.*s",
                 (unsigned)frame->origin_node, (int)message.text_length,
                 message.text ? (const char *)message.text : "");
        s_last_rssi = rssi_dbm;
        deliver_message(frame->origin_node, frame->destination_node, &message,
                        (uint32_t)frame->origin_seq);
        /* Keep a copy for this node's own accounts. Relayed mail is not
         * ours to hold: the destination keeps its own mailbox. The
         * sealed payload is stored verbatim, so the copy stays sealed. */
        if (frame->destination_node == s_self_node) {
            char account[MESH_V3_MAX_TO_BYTES + 1] = "";
            if (message.to && message.to_length) {
                memcpy(account, message.to, message.to_length);
                account[message.to_length] = 0;
            }
            (void)mailbox_store_add(frame->origin_node, account,
                                    (uint32_t)frame->origin_seq, frame->payload,
                                    frame->payload_length);
        }
        if (((++s_accepted_count) & 63U) == 1U)
            printf("[RX] %u messages accepted; last from %u (%s), RSSI %d dBm\n",
                   (unsigned)s_accepted_count, (unsigned)frame->origin_node,
                   opened == DM_OPENED ? "sealed" : "clear", rssi_dbm);
    } else if (opened != DM_UNOPENABLE ||
               !hold_envelope(frame->origin_node, (uint32_t)frame->origin_seq,
                              frame->payload, frame->payload_length)) {
        printf("[RX] Message from node %u dropped: %s\n", (unsigned)frame->origin_node,
               opened == DM_UNOPENABLE ? "sealed, could not be opened" : "unreadable payload");
    }
}

/* Any authenticated frame is a sign of life; the radio reports RSSI only. */
static void observe_origin(const mesh_v3_frame_t *frame, int rssi_dbm)
{
    if (frame->origin_node == 0 || frame->origin_node == s_self_node) return;
    uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    /* The lookup and the update must sit under the same lock, or a neighbour
     * can be inserted between them and be announced twice. */
    xSemaphoreTake(s_neighbour_mutex, portMAX_DELAY);
    bool was_new = (mesh_neighbour_find(&s_neighbours, frame->origin_node) == NULL);
    (void)mesh_neighbour_observe(&s_neighbours, frame->origin_node, rssi_dbm, 0, now_ms);
    xSemaphoreGive(s_neighbour_mutex);
    /* First time we hear this neighbour: announce ourselves and our route
     * record now instead of waiting for the 120 s timer, and prompt it to
     * do the same. */
    if (was_new) {
        queue_hello();
        announce_identity();
        queue_route_record();
        queue_route_request();
    }

    /* A node that just spoke is reachable: ask it once whether the mail we
     * hold for it already landed, and only replay on a later hearing. That
     * keeps a message that arrived from being sent twice. The outbox then
     * decides whether that entry is due, so a destination that keeps
     * failing is retried on a widening gap and eventually given up on.
     * transmit_stored() takes s_manager_mutex itself, and outbox_save() runs
     * after it returns, so neither is held under s_neighbour_mutex. */
    uint8_t queued[MESH_V3_MAX_PAYLOAD];
    size_t queued_length = 0;
    uint32_t queued_id = 0;
    if (!outbox_query_node(frame->origin_node, true) &&
        outbox_take(frame->origin_node, now_ms, queued, sizeof queued,
                    &queued_length, &queued_id)) {
        char queued_destination[6];
        node_string(frame->origin_node, queued_destination);
        uint32_t replay_seq = 0;
        if (transmit_stored(queued_destination, queued, queued_length, &replay_seq)) {
            /* The entry stays queued: its ACK clears it, its expiry backs it
             * off. The hold keeps it out of the replay path meanwhile. */
            replay_track(replay_seq, frame->origin_node, queued_id);
            (void)outbox_hold(frame->origin_node, queued_id, now_ms + MESH_REPLAY_HOLD_MS);
        } else if (outbox_backoff(frame->origin_node, queued_id, now_ms)) {
            printf("[OUTBOX] Gave up on message %u to node %u after %u replays\n",
                   (unsigned)queued_id, (unsigned)frame->origin_node,
                   (unsigned)MESH_OUTBOX_MAX_REPLAYS);
        }
        outbox_note_count();
        outbox_save();
    }
}

void handle_received_frame(const uint8_t *bytes, size_t length, int rssi_dbm)
{
    static uint32_t malformed_count, unauthenticated_count, replay_count, duplicate_count;
    if (length == 0 || length > MESH_V3_MAX_FRAME) return;
    /* mesh_node_receive() decrypts in place, so it needs its own copy. */
    uint8_t work[MESH_V3_MAX_FRAME];
    memcpy(work, bytes, length);
    mesh_v3_frame_t frame;
    mesh_node_result_t result = mesh_node_receive(&s_node, work, length,
        (uint32_t)(esp_timer_get_time() / 1000), &frame);
    switch (result.status) {
        case MESH_NODE_MALFORMED:
            if ((malformed_count++ & 63U) == 0) printf("[RX] Malformed frame ignored (%u observed)\n", (unsigned)malformed_count);
            return;
        case MESH_NODE_IGNORED: return;
        case MESH_NODE_UNAUTHENTICATED:
            if ((unauthenticated_count++ & 63U) == 0) printf("[RX] Frame failed authentication (%u observed)\n", (unsigned)unauthenticated_count);
            return;
        case MESH_NODE_REPLAY:
            if ((replay_count++ & 63U) == 0) printf("[RX] Replayed nonce ignored (%u observed)\n", (unsigned)replay_count);
            return;
        default: break;
    }
    if (result.status == MESH_NODE_DUPLICATE && (duplicate_count++ & 63U) == 0)
        printf("[RX] %u duplicate frames ignored\n", (unsigned)duplicate_count);

    /* This node is on the air again: retry a read receipt it may have missed. */
    mailbox_resend_pending_receipt(frame.origin_node);
    observe_origin(&frame, rssi_dbm);
    /* Heard again, so another node carried it: drop our queued relay of the
     * same frame instead of sending the flood a second time. */
    relay_cancel(frame.origin_node, (uint32_t)frame.origin_seq);

    /* Another device answering to our node id shares our prefix and counter
     * space, so its frames are indistinguishable from ours. Drop them: they
     * are not traffic, and relaying them would amplify the forgery. */
    if (mesh_nonce_conflict(&frame, s_self_node, s_nonce_prefix)) {
        if ((s_identity_clashes++ & 7U) == 0)
            printf("[SECURITY] Node %u identity reused by another transmitter (%u observed); check node ids\n",
                   (unsigned)s_self_node, (unsigned)s_identity_clashes);
        return;
    }

    if (result.deliver) {
        switch (frame.type) {
            case MESH_TYPE_ACK:      handle_ack_frame(&frame); break;
            case MESH_TYPE_IDENTITY: handle_identity_frame(&frame); break;
            case MESH_TYPE_HELLO:    handle_hello_frame(&frame); break;
            case MESH_TYPE_MAILBOX:  handle_mailbox_frame(&frame); break;
            case MESH_TYPE_ROUTE:    handle_route_frame(&frame); break;
            case MESH_TYPE_ROUTE_REQ: handle_route_request_frame(&frame); break;
            default:                 handle_data_frame(&frame, rssi_dbm); break;
        }
    }
    if (result.acknowledge) queue_ack(frame.origin_node, frame.origin_seq);
    if (result.relay) {
        /* Route by the transmitter's table when it knows a path; an unknown
         * source/destination keeps the flood fallback. */
        xSemaphoreTake(s_route_mutex, portMAX_DELAY);
        bool relay = mesh_route_should_relay(&s_route_table, s_self_node, &frame);
        xSemaphoreGive(s_route_mutex);
        if (relay) enqueue_relay(&frame, result.delay_ms);
    }
}
