#include "messaging/message_send.h"

#include <stdio.h>
#include <string.h>

#include "app_state.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "mesh_auth.h"
#include "mesh_crypto.h"
#include "mesh_node.h"
#include "persistence/counter_store.h"
#include "persistence/keys.h"
#include "protocol/protocol_handlers.h"

/* The AAD binds the envelope to the node that sent it, so a sealed payload
 * cannot be replayed as if another node had written it. */
static void dm_aad(uint16_t node, uint8_t aad[MESH_DM_SEALED_AAD_SIZE + 2])
{
    memcpy(aad, MESH_DM_SEALED_AAD, MESH_DM_SEALED_AAD_SIZE);
    aad[MESH_DM_SEALED_AAD_SIZE] = (uint8_t)(node & 0xFF);
    aad[MESH_DM_SEALED_AAD_SIZE + 1] = (uint8_t)(node >> 8);
}

/* Static-static ECDH on the two identity keys: no ephemeral key, so no forward
 * secrecy, but no relay or other node in range can read the envelope.
 * shortcut: a stolen identity key opens older traffic, upgrade when the payload
 * budget can carry an ephemeral exchange. Per-account keys bind the DM key to
 * the destination account name, which both ends know; the account's NVS salt
 * would not do, because it never leaves the node that made it. */
static bool dm_key(uint16_t peer_node, const char *account_name, uint8_t flags,
                   mesh_crypto_key_t *key)
{
    uint8_t peer[MESH_CRYPTO_PUBKEY_SIZE], secret[MESH_CRYPTO_KEY_SIZE];
    (void)flags;
    return pin_read(peer_node, peer) == ESP_OK && identity_ecdh(peer, secret) &&
           /* No account keeps the node-level key: a zero-length salt makes the
            * KDF use its fixed domain salt. */
           mesh_crypto_kdf(secret, MESH_DM_SEALED_AAD, key->bytes,
                           (const uint8_t *)account_name,
                           account_name ? strlen(account_name) : 0);
}

static bool seal_dm(const char *destination, const char *to, const char *from,
                    const char *account, const char *text, uint8_t *out, size_t cap,
                    size_t *out_len)
{
    uint8_t inner[MESH_V3_MAX_PAYLOAD], nonce[MESH_V3_NONCE_SIZE], sealed[MESH_V3_MAX_PAYLOAD];
    uint8_t aad[MESH_DM_SEALED_AAD_SIZE + 2];
    mesh_crypto_key_t key = { 0 };
    size_t inner_length = 0;
    uint16_t node = node_number(destination);
    if (!node || !dm_key(node, to, MESH_V3_FLAG_EPHEMERAL, &key) ||
        !mesh_v3_payload_encode_to_from(from, text, to, account, inner, sizeof inner, &inner_length)) return false;
    esp_fill_random(nonce, sizeof nonce);
    dm_aad(s_self_node, aad);
    if (!mesh_crypto_aead_seal(&key, nonce, aad, sizeof aad, inner, inner_length, sealed)) return false;
    uint8_t dm_flags = MESH_V3_FLAG_EPHEMERAL;
    return mesh_v3_sealed_dm_encode(nonce, sealed, inner_length + MESH_V3_TAG_SIZE, out, cap, out_len, dm_flags);
}

/* `account` is the name the sender sealed under; NULL means the envelope does
 * not say, so every account this node hosts is tried before the node-level
 * key. The AEAD tag decides, so a wrong guess costs one failed open. */
static bool try_open(uint16_t origin_node, const char *account, const uint8_t *nonce,
                     const uint8_t *aad, size_t aad_length, const uint8_t *sealed,
                     size_t ciphertext_length, uint8_t *plaintext,
                     mesh_data_view_t *message, uint8_t flags)
{
    mesh_crypto_key_t key = { 0 };
    if (!dm_key(origin_node, account, flags, &key) ||
        !mesh_crypto_aead_open(&key, nonce, aad, aad_length, sealed, ciphertext_length,
                               plaintext)) return false;
    return mesh_v3_payload_decode(plaintext, ciphertext_length, message);
}

dm_open_result_t dm_open_sealed(uint16_t origin_node, const uint8_t *payload,
                                size_t payload_length, mesh_data_view_t *message,
                                uint8_t *plaintext, size_t capacity,
                                const char *to_account, uint8_t flags)
{
    const uint8_t *nonce, *sealed;
    size_t sealed_length = 0;
    uint8_t aad[MESH_DM_SEALED_AAD_SIZE + 2];
    if (!mesh_v3_sealed_dm_decode(payload, payload_length, &nonce, &sealed, &sealed_length, flags))
        return DM_NOT_SEALED;
    /* aead_open takes the ciphertext length; the tag is not part of it. */
    if (sealed_length <= MESH_V3_TAG_SIZE || sealed_length - MESH_V3_TAG_SIZE > capacity)
        return DM_UNOPENABLE;
    size_t ciphertext_length = sealed_length - MESH_V3_TAG_SIZE;
    dm_aad(origin_node, aad);
    if (to_account)
        return try_open(origin_node, to_account, nonce, aad, sizeof aad, sealed,
                        ciphertext_length, plaintext, message, flags) ? DM_OPENED : DM_UNOPENABLE;
    char accounts[MESH_WEB_ACCOUNTS_MAX][MESH_V3_MAX_TO_BYTES + 1];
    unsigned count = mesh_web_enabled_accounts(accounts, MESH_WEB_ACCOUNTS_MAX);
    for (unsigned i = 0; i < count; ++i)
        if (try_open(origin_node, accounts[i], nonce, aad, sizeof aad, sealed,
                     ciphertext_length, plaintext, message, flags)) return DM_OPENED;
    return try_open(origin_node, NULL, nonce, aad, sizeof aad, sealed, ciphertext_length,
                    plaintext, message, flags) ? DM_OPENED : DM_UNOPENABLE;
}

bool send_control_frame(mesh_v3_frame_t *frame)
{
    tx_handle_t handle = 0;
    tx_frame_t *item = tx_pool_alloc(&handle);
    if (!item) { ++s_tx_control_overflows; return false; }
    size_t length = 0;
    if (!mesh_node_seal(&s_key, frame, item->bytes, sizeof item->bytes, &length)) {
        tx_pool_free(handle);
        return false;
    }
    item->type = frame->type;
    item->length = (uint16_t)length;
    if (xQueueSend(s_tx_control_queue, &handle, 0) != pdTRUE) {
        tx_pool_free(handle);
        ++s_tx_control_overflows;
        return false;
    }
    return true;
}

bool mesh_send(const char *destination, const char *to, const char *sender_name, const char *sender_account, const uint8_t *payload, size_t length, uint32_t local_handle, uint32_t *sent_id, mesh_web_send_error_t *error)
{
    bool broadcast = mesh_node_id_is_broadcast(destination);
    if(error)*error=MESH_WEB_SEND_INTERNAL;
    char active_name[MESH_MAX_NAME_BYTES + 1]; mesh_web_copy_name(active_name);
    const char *from = sender_name && *sender_name ? sender_name : active_name;
    /* An account recipient must be one the destination has announced, or the
     * message would be addressed to a mailbox that node does not host. The
     * check matches both user and node so duplicate names elsewhere cannot
     * shadow this recipient. */
    if (to && *to) {
        bool known;
        uint16_t node = node_number(destination);
        xSemaphoreTake(s_neighbour_mutex, portMAX_DELAY);
        known = mesh_identity_node(&s_identity, to, node, (uint32_t)(esp_timer_get_time() / 1000));
        xSemaphoreGive(s_neighbour_mutex);
        if (!known || broadcast) {
            if (error) *error = MESH_WEB_SEND_UNKNOWN_RECIPIENT;
            return false;
        }
    }
    uint8_t encoded[MESH_V3_MAX_PAYLOAD]; size_t encoded_length = 0;
    if ((!broadcast && !mesh_node_id_numeric_valid(destination)) || !payload || length == 0) return false;
    if (!broadcast) {
        /* A peer that just booted has not pinned our key yet, so our signed
         * record goes out ahead of the envelope. */
        const char *announce = sender_account && *sender_account ? sender_account : from;
        if (strlen(announce) <= MESH_V3_MAX_TO_BYTES) (void)queue_identity(announce);
        /* Every private message leaves sealed; without the destination's
         * pinned key the send is refused rather than sent in clear. */
        if (!seal_dm(destination, to, from, sender_account, (const char *)payload, encoded, sizeof encoded, &encoded_length)) {
            if (error) *error = MESH_WEB_SEND_UNKNOWN_RECIPIENT;
            return false;
        }
    } else if (!mesh_v3_payload_encode_to_from(from, (const char *)payload, to, sender_account, encoded, sizeof(encoded), &encoded_length)) return false;

    xSemaphoreTake(s_manager_mutex, portMAX_DELAY);
    if (strcmp(s_node_id, "NODE_UNSET") == 0 || s_self_node == 0) { xSemaphoreGive(s_manager_mutex); return false; }
    uint64_t seq = next_seq();
    uint64_t nonce = seq ? next_nonce() : 0;
    if (!seq || !nonce) {
        xSemaphoreGive(s_manager_mutex);
        printf("[TX] Send rejected: counter block exhausted\n");
        return false;
    }
    int reserved_slot = -1;
    if (!broadcast) {
        uint32_t allocated = 0;
        reserved_slot = mesh_manager_reserve(&s_message_manager, s_node_id, destination, encoded, encoded_length, &allocated);
        if (reserved_slot < 0) {
            xSemaphoreGive(s_manager_mutex);
            if(error&&reserved_slot==-2)*error=MESH_WEB_SEND_PENDING_FULL;
            printf(reserved_slot == -2 ? "[TX] Send rejected: pending table full\n" : "[TX] Send rejected: bad destination\n");
            return false;
        }
        /* The v3 sequence is the message identity; the ACK names it directly. */
        mesh_pending_entry_t *entry = &s_message_manager.pending[reserved_slot];
        entry->origin_seq = seq;
        entry->message_id = (uint32_t)seq;
        entry->local_handle = local_handle;
    }
    mesh_v3_frame_t frame = { .type = MESH_TYPE_DATA, .flags = broadcast ? MESH_V3_FLAG_BROADCAST : 0,
        .destination_node = broadcast ? 0 : (uint16_t)node_number(destination),
        .origin_node = s_self_node, .origin_seq = seq,
        .origin_hop_limit = MESH_V3_MAX_HOP_LIMIT, .remaining_hops = MESH_V3_MAX_HOP_LIMIT,
        .tx_node = s_self_node, .nonce_prefix = s_nonce_prefix, .nonce_counter = nonce,
        .payload_length = (uint8_t)encoded_length };
    memcpy(frame.payload, encoded, encoded_length);
    tx_handle_t handle = 0;
    tx_frame_t *item = tx_pool_alloc(&handle);
    size_t encoded_size = 0;
    bool ok = item && mesh_node_seal(&s_key, &frame, item->bytes, sizeof item->bytes, &encoded_size);
    if (item) {
        item->message_id = (uint32_t)seq;
        item->local_handle = local_handle;
        item->type = MESH_TYPE_DATA;
        item->awaiting_ack = !broadcast;
        item->length = (uint16_t)encoded_size;
    }
    bool status_bound = true;
    if (ok && local_handle) { status_bound = mesh_web_bind_outbound(local_handle, (uint32_t)seq, broadcast); ok = status_bound; }
    bool built = ok;
    if (ok) ok = xQueueSend(s_data_queue, &handle, 0) == pdTRUE;
    if (!ok) {
        if (item) tx_pool_free(handle);
        /* A spent pool is a full queue to the caller: both mean "no room now". */
        if (built || !item) ++s_tx_data_overflows;
    }
    bool out_of_room = built ? status_bound : !item;
    if(!ok&&error&&out_of_room)*error=MESH_WEB_SEND_QUEUE_FULL;
    if (reserved_slot >= 0) {
        if (ok) mesh_manager_commit(&s_message_manager, (size_t)reserved_slot);
        else mesh_manager_release(&s_message_manager, (size_t)reserved_slot);
    }
    xSemaphoreGive(s_manager_mutex);
    if (ok) snprintf(s_last_tx_msg, sizeof(s_last_tx_msg), "%s: %.*s",
                     destination, (int)length, payload ? (const char *)payload : "");
    if (ok && sent_id) *sent_id = (uint32_t)seq;
    if(ok&&error)*error=MESH_WEB_SEND_NONE;
    if (ok) printf("[TX] Queued DATA to %s, seq %u\n", destination, (unsigned)(uint32_t)seq);
    else printf("[TX] Send rejected: DATA queue full or packet invalid\n");
    return ok;
}

bool send_mailbox_frame(uint16_t to_node, uint8_t op, uint16_t sender_node,
                        uint32_t message_id)
{
    if (!to_node) return false;
    uint64_t seq = next_seq();
    uint64_t nonce = seq ? next_nonce() : 0;
    if (!seq || !nonce) return false;
    mesh_v3_frame_t frame = { .type = MESH_TYPE_MAILBOX, .destination_node = to_node,
        .origin_node = s_self_node, .origin_seq = seq,
        .origin_hop_limit = MESH_V3_MAX_HOP_LIMIT, .remaining_hops = MESH_V3_MAX_HOP_LIMIT,
        .tx_node = s_self_node, .nonce_prefix = s_nonce_prefix, .nonce_counter = nonce,
        .payload_length = MESH_MAILBOX_QUERY_SIZE };
    if (!mesh_v3_mailbox_encode(op, sender_node, message_id, frame.payload)) return false;
    return send_control_frame(&frame);
}

/* Resends a queued payload verbatim, so a sealed DM stays sealed. Unlike the
 * original send this reserves a pending slot, so the ACK path can confirm it and
 * the expiry path can fail it; sent_seq names the replay for both.
 * Acquires s_manager_mutex internally: callers must not hold it (the RX path
 * does not; it runs in the radio loop with no manager lock). */
bool transmit_stored(const char *destination, const uint8_t *payload,
                     size_t payload_length, uint32_t *sent_seq)
{
    xSemaphoreTake(s_manager_mutex, portMAX_DELAY);
    if (strcmp(s_node_id, "NODE_UNSET") == 0 || s_self_node == 0 || payload_length == 0 ||
        payload_length > MESH_V3_MAX_PAYLOAD) {
        xSemaphoreGive(s_manager_mutex);
        return false;
    }
    uint64_t seq = next_seq();
    uint64_t nonce = seq ? next_nonce() : 0;
    if (!seq || !nonce) {
        xSemaphoreGive(s_manager_mutex);
        return false;
    }
    uint32_t allocated = 0;
    int slot = mesh_manager_reserve(&s_message_manager, s_node_id, destination, payload,
                                    payload_length, &allocated);
    if (slot < 0) {
        xSemaphoreGive(s_manager_mutex);
        printf("[OUTBOX] Replay to %s has no pending slot; it stays queued\n", destination);
        return false;
    }
    mesh_pending_entry_t *pending = &s_message_manager.pending[slot];
    pending->origin_seq = seq;
    pending->message_id = (uint32_t)seq;
    pending->local_handle = 0;   /* no web row: the sender already reports Failed */
    mesh_v3_frame_t frame = { .type = MESH_TYPE_DATA,
        .destination_node = (uint16_t)node_number(destination),
        .origin_node = s_self_node, .origin_seq = seq,
        .origin_hop_limit = MESH_V3_MAX_HOP_LIMIT, .remaining_hops = MESH_V3_MAX_HOP_LIMIT,
        .tx_node = s_self_node, .nonce_prefix = s_nonce_prefix, .nonce_counter = nonce,
        .payload_length = (uint8_t)payload_length };
    memcpy(frame.payload, payload, payload_length);
    tx_handle_t handle = 0;
    tx_frame_t *item = tx_pool_alloc(&handle);
    size_t length = 0;
    bool ok = item && mesh_node_seal(&s_key, &frame, item->bytes, sizeof item->bytes, &length);
    if (ok) {
        item->message_id = (uint32_t)seq;
        item->type = MESH_TYPE_DATA;
        item->awaiting_ack = true;
        item->length = (uint16_t)length;
        ok = xQueueSend(s_data_queue, &handle, 0) == pdTRUE;
    }
    if (!ok && item) tx_pool_free(handle);
    if (ok) mesh_manager_commit(&s_message_manager, (size_t)slot);
    else mesh_manager_release(&s_message_manager, (size_t)slot);
    xSemaphoreGive(s_manager_mutex);
    if (ok && sent_seq) *sent_seq = (uint32_t)seq;
    if (ok) printf("[TX] Replayed a queued message to %s\n", destination);
    return ok;
}
