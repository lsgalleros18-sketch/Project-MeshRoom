#include "protocol/protocol_handlers.h"

#include <stdio.h>
#include <string.h>

#include "app_state.h"
#include "esp_timer.h"
#include "mesh_identity.h"
#include "mesh_web.h"
#include "messaging/message_receive.h"
#include "nvs.h"
#include "messaging/message_send.h"
#include "persistence/counter_store.h"
#include "persistence/keys.h"
#include "persistence/mailbox_store.h"
#include "persistence/outbox_store.h"

/* ============================================================
 * RECEIVED PROTOCOL FRAMES
 * ============================================================ */

void handle_identity_frame(const mesh_v3_frame_t *frame)
{
    mesh_identity_view_t identity;
    if (!mesh_v3_identity_decode(frame->payload, frame->payload_length, &identity)) return;
    /* A record may only speak for the node that transmitted it. */
    if (identity.node != frame->origin_node) return;
    char user[MESH_V3_MAX_TO_BYTES + 1];
    memcpy(user, identity.user, identity.user_length); user[identity.user_length] = 0;
    uint8_t message[64], pinned[MESH_CRYPTO_PUBKEY_SIZE];
    size_t message_length = 0;
    /* A failed record is dropped here: it must not replace or unverify the
     * account pin already held for this node. */
    if (!mesh_identity_signed_bytes(identity.node, user, identity.user_length,
            identity.issued, message, sizeof message, &message_length) ||
        !mesh_crypto_identity_verify(identity.pubkey, message, message_length,
                                     identity.signature)) return;
    bool pinned_now = false;
    esp_err_t pin = pin_read(identity.node, pinned);
    if (pin == ESP_ERR_NVS_NOT_FOUND) {
        if (!pin_write(identity.node, identity.pubkey)) {
            printf("[IDENTITY] Node %u key pin write failed; record ignored\n", (unsigned)identity.node);
            return;
        }
        char fingerprint[9];
        pubkey_fingerprint(identity.pubkey, fingerprint);
        printf("[IDENTITY] Node %u key %s first seen\n", (unsigned)identity.node, fingerprint);
        pinned_now = true;
    } else if (pin == ESP_OK) {
        if (memcmp(pinned, identity.pubkey, sizeof pinned) != 0) {
            printf("[SECURITY] Node %u signed as a different key; record ignored (identity forget %u to re-pin)\n",
                   (unsigned)identity.node, (unsigned)identity.node);
            return;
        }
    } else {
        printf("[IDENTITY] Node %u pin read failed (%s); record ignored\n",
               (unsigned)identity.node, esp_err_to_name(pin));
        return;
    }
    xSemaphoreTake(s_neighbour_mutex, portMAX_DELAY);
    (void)mesh_identity_observe(&s_identity, frame->origin_node, user,
        identity.user_length, true, (uint32_t)(esp_timer_get_time() / 1000));
    xSemaphoreGive(s_neighbour_mutex);
    printf("[RX] Node %u serves account %s\n", (unsigned)frame->origin_node, user);
    if (pinned_now) receive_release_held(identity.node);
}

void handle_hello_frame(const mesh_v3_frame_t *frame)
{
    /* Being listed in a neighbour's HELLO is what proves the link works
     * both ways; hearing its beacon alone only proves one direction. */
    uint16_t listed[MESH_HELLO_MAX_LISTED]; size_t count = 0;
    if (!mesh_hello_decode(frame->payload, frame->payload_length, listed,
                           MESH_HELLO_MAX_LISTED, &count)) return;
    xSemaphoreTake(s_neighbour_mutex, portMAX_DELAY);
    for (size_t i = 0; i < count; ++i)
        if (listed[i] == s_self_node) {
            mesh_neighbour_mark_two_way(&s_neighbours, frame->origin_node, true);
            break;
        }
    xSemaphoreGive(s_neighbour_mutex);
}

void handle_mailbox_frame(const mesh_v3_frame_t *frame)
{
    uint8_t op = 0; uint16_t sender_node = 0; uint32_t message_id = 0;
    if (!mesh_v3_mailbox_decode(frame->payload, frame->payload_length, &op,
                                &sender_node, &message_id)) return;
    if (op == MESH_MAILBOX_OP_QUERY) {
        /* Only this node may speak for its own mailbox. */
        if (frame->destination_node == s_self_node) {
            bool present = mailbox_has(sender_node, message_id);
            (void)send_mailbox_frame(frame->origin_node,
                                     present ? MESH_MAILBOX_OP_PRESENT
                                             : MESH_MAILBOX_OP_ABSENT,
                                     sender_node, message_id);
            printf("[MAILBOX] Query from node %u for message %u: %s\n",
                   (unsigned)sender_node, (unsigned)message_id,
                   present ? "held" : "absent");
        }
    } else if (op == MESH_MAILBOX_OP_READ) {
        /* The recipient opened a message we sent. Its frame origin
         * is the reader, so one node cannot claim another's read. */
        if (frame->destination_node == s_self_node &&
            sender_node == frame->origin_node) {
            char reader[8];
            node_string(frame->origin_node, reader);
            mesh_web_read(message_id, reader);
            printf("[RX] Node %u read message %u\n",
                   (unsigned)frame->origin_node, (unsigned)message_id);
        }
    } else if (sender_node == s_self_node) {
        /* An answer to our startup query. PRESENT means the retry is
         * pointless, so the entry goes; anything else keeps it. */
        if (op == MESH_MAILBOX_OP_PRESENT) {
            if (outbox_drop(frame->origin_node, message_id)) {
                outbox_note_count();
                outbox_save();
                printf("[OUTBOX] Node %u already holds message %u; retry dropped\n",
                       (unsigned)frame->origin_node, (unsigned)message_id);
            }
        } else {
            printf("[OUTBOX] Node %u does not hold message %u; it stays queued\n",
                   (unsigned)frame->origin_node, (unsigned)message_id);
        }
    }
}

void handle_route_frame(const mesh_v3_frame_t *frame)
{
    mesh_route_record_t record; const uint8_t *signature = NULL;
    uint8_t pinned[MESH_CRYPTO_PUBKEY_SIZE];
    /* Only the origin's pinned key may speak for its links. A record
     * that fails any check is dropped; these arrive every 2 min, so
     * silence is cheaper than a log line per bad frame. */
    if (!mesh_route_decode(frame->payload, frame->payload_length, &record, &signature) ||
        !mesh_route_record_acceptable(&record, frame->origin_node) ||
        pin_read(record.origin, pinned) != ESP_OK ||
        !mesh_route_verify(&record, signature, pinned)) return;
    xSemaphoreTake(s_route_mutex, portMAX_DELAY);
    bool stored = mesh_route_table_observe(&s_route_table, &record,
        (uint32_t)(esp_timer_get_time() / 1000));
    xSemaphoreGive(s_route_mutex);
    if (stored)
        printf("[ROUTE] Node %u record seq %u (%u links)\n",
               (unsigned)record.origin, (unsigned)record.seq,
               (unsigned)record.num_links);
}

void handle_route_request_frame(const mesh_v3_frame_t *frame)
{
    /* One-hop broadcast: answer with our signed record so the asker does not
     * wait for the next refresh. */
    if (frame->destination_node != 0 || frame->origin_node == s_self_node) return;
    queue_route_record();
}

/* ============================================================
 * LOCAL ANNOUNCEMENTS
 * ============================================================ */

/* Announces one local account so peers can address user@node. One frame per
 * account, broadcast one hop, priced from the control bucket. */
bool queue_identity(const char *user)
{
    uint8_t payload[MESH_V3_MAX_PAYLOAD], message[64], signature[MESH_CRYPTO_SIG_SIZE];
    uint8_t pub[MESH_CRYPTO_PUBKEY_SIZE];
    size_t payload_length = 0, message_length = 0;
    uint32_t issued = (uint32_t)(esp_timer_get_time() / 1000000);
    /* Without a signing key the record could never be pinned, so sending one
     * would only add noise. */
    if (!identity_pub(pub) ||
        !mesh_identity_signed_bytes(s_self_node, user, strlen(user), issued, message,
                                    sizeof message, &message_length) ||
        !identity_sign(message, message_length, signature) ||
        !mesh_v3_identity_encode_signed(s_self_node, user, issued, pub, signature, payload,
                                        sizeof payload, &payload_length)) return false;
    uint64_t seq = next_seq();
    uint64_t nonce = seq ? next_nonce() : 0;
    if (!seq || !nonce) return false;
    mesh_v3_frame_t frame = { .type = MESH_TYPE_IDENTITY, .flags = MESH_V3_FLAG_BROADCAST,
        .destination_node = 0, .origin_node = s_self_node, .origin_seq = seq,
        .origin_hop_limit = 1, .remaining_hops = 1, .tx_node = s_self_node,
        .nonce_prefix = s_nonce_prefix, .nonce_counter = nonce,
        .payload_length = (uint8_t)payload_length };
    memcpy(frame.payload, payload, payload_length);
    return send_control_frame(&frame);
}

void announce_identity(void)
{
    char names[MESH_WEB_ACCOUNTS_MAX][MESH_V3_MAX_TO_BYTES + 1];
    unsigned count = mesh_web_enabled_accounts(names, MESH_WEB_ACCOUNTS_MAX);
    for (unsigned i = 0; i < count; ++i) (void)queue_identity(names[i]);
}

/* HELLO beacon: one hop, broadcast, listing the neighbours heard recently.
 * It carries no manager slot, so it goes on the control queue. */
void queue_hello(void)
{
    uint16_t heard[MESH_HELLO_MAX_LISTED];
    size_t count = 0;
    for (size_t i = 0; i < MESH_NEIGHBOUR_LIMIT; ++i) {
        const mesh_neighbour_t *nb = &s_neighbours.entries[i];
        if (nb->used && nb->missed < MESH_NEIGHBOUR_MISSED_DOWN && nb->node != s_self_node)
            heard[count++] = nb->node;
    }
    uint8_t payload[MESH_HELLO_MAX_PAYLOAD];
    size_t payload_length = mesh_hello_encode(heard, count, payload, sizeof payload);
    uint64_t seq = payload_length ? next_seq() : 0;
    uint64_t nonce = seq ? next_nonce() : 0;
    if (!payload_length || !seq || !nonce) return;

    mesh_v3_frame_t frame = { .type = MESH_TYPE_HELLO, .flags = MESH_V3_FLAG_BROADCAST,
        .destination_node = 0, .origin_node = s_self_node, .origin_seq = seq,
        .origin_hop_limit = 1, .remaining_hops = 1, .tx_node = s_self_node,
        .nonce_prefix = s_nonce_prefix, .nonce_counter = nonce,
        .payload_length = (uint8_t)payload_length };
    memcpy(frame.payload, payload, payload_length);
    (void)send_control_frame(&frame);
}

void queue_route_request(void)
{
    uint64_t seq = next_seq();
    uint64_t nonce = seq ? next_nonce() : 0;
    if (!seq || !nonce) return;
    mesh_v3_frame_t frame = { .type = MESH_TYPE_ROUTE_REQ, .flags = MESH_V3_FLAG_BROADCAST,
        .destination_node = 0, .origin_node = s_self_node, .origin_seq = seq,
        .origin_hop_limit = 1, .remaining_hops = 1, .tx_node = s_self_node,
        .nonce_prefix = s_nonce_prefix, .nonce_counter = nonce, .payload_length = 0 };
    (void)send_control_frame(&frame);
}

/* Signed link-state record: this node's live links, broadcast one hop so
 * direct neighbours can build the graph. Refreshed on its own timer, well
 * inside the record TTL, and carrying a sequence that survives reboots. */
void queue_route_record(void)
{
    mesh_route_record_t record = { .origin = s_self_node,
        .seq = (uint32_t)next_route_seq(),
        .issued = (uint32_t)(esp_timer_get_time() / 1000000), .num_links = 0 };
    if (!record.seq || !identity_ready()) return;
    xSemaphoreTake(s_neighbour_mutex, portMAX_DELAY);
    for (size_t i = 0; i < MESH_NEIGHBOUR_LIMIT && record.num_links < MESH_ROUTE_MAX_LINKS; ++i) {
        const mesh_neighbour_t *nb = &s_neighbours.entries[i];
        if (!nb->used || nb->missed >= MESH_NEIGHBOUR_MISSED_DOWN || nb->node == s_self_node)
            continue;
        /* Lower cost is a better link: 50 (4 bars) .. 250 (0 bars). */
        record.links[record.num_links++] = (mesh_route_link_t){
            .neighbor = nb->node,
            .cost = (uint8_t)(250u - (unsigned)mesh_signal_bars(nb->rssi_dbm) * 50u),
            .flags = nb->two_way ? MESH_ROUTE_FLAG_TWO_WAY : 0 };
    }
    xSemaphoreGive(s_neighbour_mutex);

    uint8_t message[256], signature[MESH_IDENTITY_SIGNATURE_SIZE], payload[MESH_V3_MAX_PAYLOAD];
    size_t message_length = 0, payload_length = 0;
    if (!mesh_route_signed_bytes(record.origin, record.seq, record.issued, record.links,
                                 record.num_links, message, sizeof message, &message_length) ||
        !identity_sign(message, message_length, signature) ||
        !mesh_route_encode(&record, signature, payload, sizeof payload, &payload_length))
        return;
    uint64_t seq = next_seq();
    uint64_t nonce = seq ? next_nonce() : 0;
    if (!seq || !nonce) return;
    mesh_v3_frame_t frame = { .type = MESH_TYPE_ROUTE, .flags = MESH_V3_FLAG_BROADCAST,
        .destination_node = 0, .origin_node = s_self_node, .origin_seq = seq,
        .origin_hop_limit = 1, .remaining_hops = 1, .tx_node = s_self_node,
        .nonce_prefix = s_nonce_prefix, .nonce_counter = nonce,
        .payload_length = (uint8_t)payload_length };
    memcpy(frame.payload, payload, payload_length);
    if (!send_control_frame(&frame)) return;
    /* This node is the source of every local Dijkstra, so keep its own record
     * in the table too; it never hears its own broadcast. */
    xSemaphoreTake(s_route_mutex, portMAX_DELAY);
    (void)mesh_route_table_observe(&s_route_table, &record,
                                   (uint32_t)(esp_timer_get_time() / 1000));
    xSemaphoreGive(s_route_mutex);
}
