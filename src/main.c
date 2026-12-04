#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <strings.h>

#include "mesh_protocol.h"
#include "mesh_manager.h"
#include "mesh_web.h"
#include "mesh_storage.h"
#include "mesh_memory.h"
#include "mesh_radio.h"
#include "mesh_crypto.h"
#include "mesh_filter.h"
#include "mesh_auth.h"

#include "mesh_node.h"
#include "mesh_relay.h"

#include "driver/gpio.h"
#include "driver/rmt_tx.h"
#include "driver/rmt_encoder.h"
#include "driver/uart.h"
#include "esp_err.h"
#include "esp_random.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "nvs.h"
#include "esp_system.h"
#include "mesh_neighbour.h"
#include "mesh_identity.h"
#include "mesh_hold.h"
#include "mesh_outbox.h"
#include "mesh_mailbox.h"
#include "mesh_airtime.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

/* ============================================================
 * Project Meshroom - SX1278 mesh firmware
 *
 * ESP32-S3 N16R8
 * RA-01 / SX1278 433 MHz
 *
 * Serial commands:
 *   help
 *   id 1234 (read-only after setup)
 *   status
 *   send 2345 Hello there
 *   send * Broadcast test
 *
 * - Node identity and Display Name are stored in NVS; message history is RAM-only.
 * - DATA delivery is confirmed by matching ACK packets.
 * - DIO0 is wired but this test polls IRQ registers over SPI.
 * ============================================================ */

/* ---------- Serial command queue ---------- */

#define NODE_ID_MAX_LENGTH  MESH_NODE_ID_LEN
#define ACK_QUEUE_DEPTH 8
#define RELAY_QUEUE_DEPTH 8
#define TX_CONTROL_QUEUE_DEPTH 8
#define TX_DATA_QUEUE_DEPTH 24
#define SERIAL_LINE_LENGTH  256
#define SERIAL_UART_NUM      UART_NUM_0
#define SERIAL_UART_RX_BUFFER_SIZE 2048

typedef enum {
    CMD_STATUS,
    CMD_NEIGHBOURS
} command_type_t;

typedef struct {
    command_type_t type;
} serial_command_t;

typedef struct {
    uint8_t bytes[MESH_V3_MAX_FRAME];
    uint16_t length;
    uint32_t message_id;
    uint32_t local_handle;
    uint8_t type;
    bool awaiting_ack;
    uint64_t due_ms; /* relay only: earliest time this frame may go out */
} tx_item_t;

/* Queue copies are by value: 4 DATA + 4 ACK items use about 2.1 KiB. */

static QueueHandle_t s_command_queue;
static QueueHandle_t s_data_queue;
static QueueHandle_t s_ack_queue;
static SemaphoreHandle_t s_radio_init_done;
static esp_err_t s_radio_init_result = ESP_FAIL;
static SemaphoreHandle_t s_manager_mutex;
static SemaphoreHandle_t s_counter_mutex;
static QueueHandle_t s_tx_control_queue;

static char s_node_id[NODE_ID_MAX_LENGTH + 1] = "NODE_UNSET";
static char s_display_name[MESH_MAX_NAME_BYTES + 1] = "Mesh Node";
/* CLI submits and radio reports results through the manager under s_manager_mutex. */
static mesh_manager_t s_message_manager;
/* Frame acceptance is owned by radio_task; see mesh_node.h. */
static mesh_node_t s_node;
static mesh_dedup_entry_t *s_dedup_entries;
static mesh_crypto_key_t s_key;
static uint32_t s_nonce_prefix;
static mesh_neighbour_table_t s_neighbours;
/* Account announcements, written by radio_task and read by the web layer;
 * both take s_neighbour_mutex. */
static mesh_identity_table_t s_identity;
/* radio_task owns the outbox; the counter is mirrored for the drawer. */
static mesh_outbox_t s_outbox;
/* Mail this node received and keeps for its accounts, so a sender's startup
 * query can find out whether a "Failed" message actually landed. */
static mesh_mailbox_t s_mailbox;
static mesh_hold_t s_hold;
static unsigned s_waiting_retry;
/* This node's signing key. shortcut: stored in plaintext NVS, the same
 * protection the shared mesh key already has; wrap it once NVS encryption or
 * per-node provisioning exists. */
static uint8_t s_id_priv[MESH_CRYPTO_ID_KEY_SIZE], s_id_pub[MESH_CRYPTO_PUBKEY_SIZE];
static bool s_id_ready;
/* radio_task owns the table. Writers lock it and so does the one foreign
 * reader (the web task); the console paths already run in radio_task. */
static SemaphoreHandle_t s_neighbour_mutex;
static mesh_airtime_t s_airtime;
static mesh_counter_block_t s_seq_block;
static mesh_counter_block_t s_nonce_block;
static SemaphoreHandle_t s_counter_mutex;
static QueueHandle_t s_relay_queue;
static uint16_t s_self_node;
static uint32_t s_relay_drops;
static uint32_t s_tx_control_overflows;
static uint32_t s_tx_data_overflows;

static uint32_t s_ack_queue_overflows;
static uint32_t s_ack_tx_failures;
static uint32_t s_identity_clashes;
static uint8_t s_consecutive_acks;

static void onboard_rgb(rmt_channel_handle_t channel,rmt_encoder_handle_t encoder,uint8_t red,uint8_t green,uint8_t blue)
{
    if(!channel||!encoder)return;
    uint8_t grb[]={green,red,blue};rmt_transmit_config_t tx={.loop_count=0};
    if(rmt_transmit(channel,encoder,grb,sizeof(grb),&tx)==ESP_OK)(void)rmt_tx_wait_all_done(channel,100);
}

static void reset_button_task(void *unused)
{
    (void)unused;
    gpio_config_t button={.pin_bit_mask=1ULL<<GPIO_NUM_0,.mode=GPIO_MODE_INPUT,.pull_up_en=GPIO_PULLUP_ENABLE,.pull_down_en=GPIO_PULLDOWN_DISABLE,.intr_type=GPIO_INTR_DISABLE};
    if(gpio_config(&button)!=ESP_OK){vTaskDelete(NULL);return;}
    rmt_channel_handle_t led=NULL;rmt_encoder_handle_t encoder=NULL;
    const rmt_tx_channel_config_t channel_cfg={.gpio_num=GPIO_NUM_48,.clk_src=RMT_CLK_SRC_DEFAULT,.resolution_hz=10000000,.mem_block_symbols=64,.trans_queue_depth=1,.flags={.invert_out=0,.with_dma=0,.init_level=0}};
    const rmt_bytes_encoder_config_t encoder_cfg={.bit0={.level0=1,.duration0=4,.level1=0,.duration1=8},.bit1={.level0=1,.duration0=8,.level1=0,.duration1=4},.flags={.msb_first=1}};
    if(rmt_new_tx_channel(&channel_cfg,&led)==ESP_OK&&rmt_new_bytes_encoder(&encoder_cfg,&encoder)==ESP_OK)(void)rmt_enable(led);
    bool was_pressed=false,presence_armed=false;uint64_t pressed_at=0;int last_color=-1;
    for(;;){
        bool pressed=gpio_get_level(GPIO_NUM_0)==0;uint64_t now=(uint64_t)esp_timer_get_time();
        if(pressed&&!was_pressed){pressed_at=now;last_color=-1;presence_armed=false;was_pressed=true;}
        if(pressed&&was_pressed&&now-pressed_at>=3000000ULL){
            /* The hold that counts toward a reset also proves someone is at the
             * node: a first-admin claim needs it, and releasing before 5 s still
             * avoids the reset. */
            if(!presence_armed){presence_armed=true;mesh_web_physical_presence();}
            int color=(int)(((now-pressed_at-3000000ULL)/350000ULL)%3U);if(color!=last_color){last_color=color;if(color==0)onboard_rgb(led,encoder,255,0,0);else if(color==1)onboard_rgb(led,encoder,255,100,0);else onboard_rgb(led,encoder,0,255,0);}}
        if(!pressed&&was_pressed){uint64_t held=now-pressed_at;was_pressed=false;if(held>=5000000ULL){if(mesh_web_factory_reset_physical()!=ESP_OK)printf("[RESET] Hardware factory reset could not start.\n");}onboard_rgb(led,encoder,0,0,0);last_color=-1;}
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

static void copy_node_id(char id[MESH_NODE_ID_LEN + 1])
{
    xSemaphoreTake(s_manager_mutex, portMAX_DELAY);
    snprintf(id, MESH_NODE_ID_LEN + 1, "%s", s_node_id);
    xSemaphoreGive(s_manager_mutex);
}

static uint16_t node_number(const char *id)
{
    unsigned value = 0;
    for (const char *p = id; p && *p >= '0' && *p <= '9'; ++p) value = value * 10U + (unsigned)(*p - '0');
    return (uint16_t)value;
}

static void node_string(uint16_t node, char out[6])
{
    snprintf(out, 6, "%u", (unsigned)node);
}

/* A 256-value block is reserved in NVS before use, so a reboot can only skip
 * the unused tail of its block and never hands out a value twice. */
static uint64_t take_counter(mesh_counter_block_t *block, const char *nvs_key)
{
    uint64_t value = 0;
    if (!block || !nvs_key || !s_counter_mutex) return 0;
    xSemaphoreTake(s_counter_mutex, portMAX_DELAY);
    if (!mesh_counter_block_take(block, &value)) {
        nvs_handle_t h;
        uint64_t stored = block->limit;
        if (nvs_open("meshroom", NVS_READWRITE, &h) == ESP_OK) {
            (void)nvs_get_u64(h, nvs_key, &stored);
            mesh_counter_block_init(block, stored);
            (void)nvs_set_u64(h, nvs_key, mesh_counter_block_persist(block));
            (void)nvs_commit(h);
            nvs_close(h);
        }
        if (!mesh_counter_block_take(block, &value)) value = 0;
    }
    xSemaphoreGive(s_counter_mutex);
    return value;
}

/* shortcut: one build-time shared key until provisioning exists (Phase 3),
 * replaced by key material entered once by the operator. */
static const uint8_t s_dev_key[MESH_CRYPTO_KEY_SIZE] = {
    0x4d,0x65,0x73,0x68,0x52,0x6f,0x6f,0x6d,0x20,0x64,0x65,0x76,0x20,0x6b,0x65,0x79,
    0x20,0x6e,0x6f,0x74,0x20,0x61,0x20,0x73,0x65,0x63,0x72,0x65,0x74,0x21,0x21,0x21
};

static void keys_load(void)
{
    nvs_handle_t h;
    bool stored = false;
    if (nvs_open("meshroom", NVS_READWRITE, &h) == ESP_OK) {
        size_t length = sizeof s_key.bytes;
        stored = nvs_get_blob(h, "mesh_key", s_key.bytes, &length) == ESP_OK &&
                 length == sizeof s_key.bytes;
        /* The prefix is derived below, not stored: a random one per node can
         * collide and nothing could check it. */
        uint64_t seq = 0, nonce = 0;
        (void)nvs_get_u64(h, "seq_next", &seq);
        (void)nvs_get_u64(h, "nonce_next", &nonce);
        if (seq == 0) seq = 1;
        if (nonce == 0) nonce = 1;
        mesh_counter_block_init(&s_seq_block, seq);
        mesh_counter_block_init(&s_nonce_block, nonce);
        (void)nvs_set_u64(h, "seq_next", mesh_counter_block_persist(&s_seq_block));
        (void)nvs_set_u64(h, "nonce_next", mesh_counter_block_persist(&s_nonce_block));
        (void)nvs_commit(h);
        nvs_close(h);
    }
    s_nonce_prefix = mesh_nonce_prefix(s_self_node);
    if (!stored) {
        memcpy(s_key.bytes, s_dev_key, sizeof s_dev_key);
        printf("[CRYPTO] No stored key; using the build-time development key.\n");
    } else {
        printf("[CRYPTO] Using stored key\n");
    }
    /* Fingerprint the key actually in use, not the empty buffer read above. */
    char fingerprint[9];
    if (mesh_crypto_key_fingerprint(&s_key, fingerprint)) {
        printf("[CRYPTO] Key fingerprint %s%s\n", fingerprint,
               stored ? "" : " (development key)");
        mesh_web_set_key_fingerprint(fingerprint);
    } else {
        printf("[CRYPTO] Key fingerprint unavailable\n");
    }
    printf("[CRYPTO] Nonce prefix %08x (derived from node id)\n", (unsigned)s_nonce_prefix);
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool key_from_hex(const char *hex, mesh_crypto_key_t *out)
{
    if (!hex || !out || strlen(hex) != MESH_CRYPTO_KEY_SIZE * 2) return false;
    for (size_t i = 0; i < MESH_CRYPTO_KEY_SIZE; ++i) {
        int hi = hex_nibble(hex[i * 2]);
        int lo = hex_nibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        out->bytes[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

/* Stores the key and reboots so no task ever seals with a half-written key.
 * The key itself never reaches the console: only its fingerprint does, which is
 * enough to tell whether every node holds the same one. */
static bool keys_store_and_restart(const mesh_crypto_key_t *key)
{
    nvs_handle_t h;
    if (nvs_open("meshroom", NVS_READWRITE, &h) != ESP_OK) return false;
    bool ok = nvs_set_blob(h, "mesh_key", key->bytes, sizeof key->bytes) == ESP_OK &&
              nvs_commit(h) == ESP_OK;
    nvs_close(h);
    if (!ok) return false;
    char fingerprint[9] = "????????";
    (void)mesh_crypto_key_fingerprint(key, fingerprint);
    printf("[CRYPTO] Stored key %s; restarting to apply.\n", fingerprint);
    vTaskDelay(pdMS_TO_TICKS(100)); /* let the line flush before the reboot */
    esp_restart();
    return true;
}

static bool pin_read(uint16_t node, uint8_t out[MESH_CRYPTO_PUBKEY_SIZE]);
static bool queue_identity(const char *user);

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
 * the destination account's salt so compromise of one account's key does not
 * expose others. */
static bool dm_key(uint16_t peer_node, const char *account_name, uint8_t flags,
                 mesh_crypto_key_t *key)
{
    uint8_t peer[MESH_CRYPTO_PUBKEY_SIZE], static_secret[MESH_CRYPTO_KEY_SIZE];
    const uint8_t *account_salt = account_name ? mesh_web_account_salt(account_name) : NULL;
    bool r = s_id_ready && pin_read(peer_node, peer) &&
               mesh_crypto_ecdh(s_id_priv, peer, static_secret);
    if (!r) return false;
    /* The current wire format carries no ephemeral public key. Keep the
     * advertised flag for compatibility, but derive the key from the supported
     * static identity exchange until the wire format is extended. */
    (void)flags;
    r = mesh_crypto_kdf(static_secret, MESH_DM_SEALED_AAD, key->bytes,
                        account_salt, account_name ? MESH_AUTH_SALT : 0);
    return r;
}

static bool seal_dm(const char *destination, const char *to, const char *from,
                    const char *text, uint8_t *out, size_t cap, size_t *out_len)
{
    uint8_t inner[MESH_V3_MAX_PAYLOAD], nonce[MESH_V3_NONCE_SIZE], sealed[MESH_V3_MAX_PAYLOAD];
    uint8_t aad[MESH_DM_SEALED_AAD_SIZE + 2];
    mesh_crypto_key_t key = { 0 };
    size_t inner_length = 0;
    uint16_t node = node_number(destination);
    if (!node || !dm_key(node, to, MESH_V3_FLAG_EPHEMERAL, &key) ||
        !mesh_v3_payload_encode_to(from, text, to, inner, sizeof inner, &inner_length)) return false;
    esp_fill_random(nonce, sizeof nonce);
    dm_aad(s_self_node, aad);
    if (!mesh_crypto_aead_seal(&key, nonce, aad, sizeof aad, inner, inner_length, sealed)) return false;
    uint8_t dm_flags = MESH_V3_FLAG_EPHEMERAL;
    return mesh_v3_sealed_dm_encode(nonce, sealed, inner_length + MESH_V3_TAG_SIZE, out, cap, out_len, dm_flags);
}

typedef enum { DM_NOT_SEALED, DM_OPENED, DM_UNOPENABLE } dm_open_result_t;

/* UNOPENABLE is separate from NOT_SEALED so the caller can hold an envelope
 * whose sender's key has not arrived yet. */
static dm_open_result_t open_sealed_dm(uint16_t origin_node, const uint8_t *payload,
                                       size_t payload_length, mesh_data_view_t *message,
                                       uint8_t *plaintext, size_t capacity,
                                       const char *to_account, uint8_t flags)
{
    const uint8_t *nonce, *sealed;
    size_t sealed_length = 0;
    uint8_t aad[MESH_DM_SEALED_AAD_SIZE + 2];
    mesh_crypto_key_t key = { 0 };
    if (!mesh_v3_sealed_dm_decode(payload, payload_length, &nonce, &sealed, &sealed_length, flags))
        return DM_NOT_SEALED;
    if (!dm_key(origin_node, to_account, flags, &key) || sealed_length > capacity) return DM_UNOPENABLE;
    dm_aad(origin_node, aad);
    if (!mesh_crypto_aead_open(&key, nonce, aad, sizeof aad, sealed, sealed_length, plaintext))
        return DM_UNOPENABLE;
    return mesh_v3_payload_decode(plaintext, sealed_length - MESH_V3_TAG_SIZE, message)
               ? DM_OPENED : DM_UNOPENABLE;
}

static bool mesh_send(const char *destination, const char *to, const char *sender_name, const uint8_t *payload, size_t length, uint32_t local_handle, uint32_t *sent_id, mesh_web_send_error_t *error)
{
    bool broadcast = mesh_node_id_is_broadcast(destination);
    if (error) *error = MESH_WEB_SEND_INTERNAL;
    char active_name[MESH_MAX_NAME_BYTES + 1]; mesh_web_copy_name(active_name);
    const char *from = sender_name && *sender_name ? sender_name : active_name;
    /* An account recipient must be one the destination has announced, or the
     * message would be addressed to a mailbox that node does not host. */
    if (to && *to) {
        uint16_t host = 0; bool known;
        xSemaphoreTake(s_neighbour_mutex, portMAX_DELAY);
        known = mesh_identity_node(&s_identity, to, (uint32_t)(esp_timer_get_time() / 1000), &host);
        xSemaphoreGive(s_neighbour_mutex);
        if (!known || broadcast || host != node_number(destination)) {
            if (error) *error = MESH_WEB_SEND_UNKNOWN_RECIPIENT;
            return false;
        }
    }
    uint8_t encoded[MESH_V3_MAX_PAYLOAD]; size_t encoded_length = 0;
    if ((!broadcast && !mesh_node_id_numeric_valid(destination)) || !payload || length == 0) return false;
    if (to && *to) {
        /* A peer that just booted has not pinned our key yet, so our signed
         * record goes out ahead of the envelope. */
        if (strlen(from) <= MESH_V3_MAX_TO_BYTES) (void)queue_identity(from);
        /* A per-account DM must never leave in clear: without the destination's
         * pinned key the send is refused rather than downgraded. */
        if (!seal_dm(destination, to, from, (const char *)payload, encoded, sizeof encoded, &encoded_length)) {
            if (error) *error = MESH_WEB_SEND_UNKNOWN_RECIPIENT;
            return false;
        }
    } else if (!mesh_v3_payload_encode_to(from, (const char *)payload, to, encoded, sizeof(encoded), &encoded_length)) return false;

    xSemaphoreTake(s_manager_mutex, portMAX_DELAY);
    if (strcmp(s_node_id, "NODE_UNSET") == 0 || s_self_node == 0) { xSemaphoreGive(s_manager_mutex); return false; }
    uint64_t seq = take_counter(&s_seq_block, "seq_next");
    uint64_t nonce = seq ? take_counter(&s_nonce_block, "nonce_next") : 0;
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
    tx_item_t item = { .message_id = (uint32_t)seq, .local_handle = local_handle,
        .type = MESH_TYPE_DATA, .awaiting_ack = !broadcast };
    size_t encoded_size = 0;
    bool ok = mesh_node_seal(&s_key, &frame, item.bytes, sizeof(item.bytes), &encoded_size);
    item.length = (uint16_t)encoded_size;
    bool status_bound = true;
    if (ok && local_handle) { status_bound = mesh_web_bind_outbound(local_handle, (uint32_t)seq, broadcast); ok = status_bound; }
    bool serialized = ok;
    if (ok) ok = xQueueSend(s_data_queue, &item, 0) == pdTRUE;
    if (!ok && serialized) ++s_tx_data_overflows;
    if (!ok && error && serialized && status_bound) *error = MESH_WEB_SEND_QUEUE_FULL;
    if (reserved_slot >= 0) {
        if (ok) mesh_manager_commit(&s_message_manager, (size_t)reserved_slot);
        else mesh_manager_release(&s_message_manager, (size_t)reserved_slot);
    }
    xSemaphoreGive(s_manager_mutex);
    if (ok && sent_id) *sent_id = (uint32_t)seq;
    if (ok && error) *error = MESH_WEB_SEND_NONE;
    if (ok) printf("[TX] Queued DATA to %s, seq %u\n", destination, (unsigned)(uint32_t)seq);
    else printf("[TX] Send rejected: DATA queue full or packet invalid\n");
    return ok;
}

/* The serialized queues are 0.9 KB and 1.9 KB; keeping them off the 4 KB radio
 * task stack matters more than reusing the space. Only that task saves, and the
 * loads run in app_main before it starts, so one buffer each is enough. */
static uint8_t s_outbox_blob[MESH_OUTBOX_BLOB_MAX];
static uint8_t s_mailbox_blob[MESH_MAILBOX_BLOB_MAX];

static void outbox_save(void)
{
    uint8_t *blob = s_outbox_blob;
    size_t length = mesh_outbox_serialize(&s_outbox, blob, sizeof s_outbox_blob,
                                          (uint32_t)(esp_timer_get_time() / 1000));
    nvs_handle_t h = 0;
    bool ok = length && nvs_open("meshroom", NVS_READWRITE, &h) == ESP_OK;
    if (ok) {
        ok = nvs_set_blob(h, "outbox", blob, length) == ESP_OK && nvs_commit(h) == ESP_OK;
        nvs_close(h);
    }
    /* The drawer's retry count is only honest while this write succeeds. */
    mesh_web_set_queue_persist_failed(!ok);
    if (!ok) printf("[OUTBOX] Could not persist the retry queue\n");
}

static void outbox_load(void)
{
    uint8_t *blob = s_outbox_blob;
    size_t length = sizeof s_outbox_blob;
    nvs_handle_t h = 0;
    mesh_outbox_init(&s_outbox);
    if (nvs_open("meshroom", NVS_READONLY, &h) != ESP_OK) return;
    if (nvs_get_blob(h, "outbox", blob, &length) == ESP_OK)
        (void)mesh_outbox_load(&s_outbox, blob, length,
                               (uint32_t)(esp_timer_get_time() / 1000));
    nvs_close(h);
    s_waiting_retry = mesh_outbox_count(&s_outbox);
    mesh_web_set_waiting_retry(s_waiting_retry);
    if (s_waiting_retry) printf("[OUTBOX] %u message(s) waiting for their node\n", s_waiting_retry);
}

static bool s_mailbox_dirty;
static uint32_t s_mailbox_dirty_ms;
/* Stores since the last write, so the debounce can be seen folding a burst into
 * one NVS commit. */
static unsigned s_mailbox_pending;

static void mailbox_save(void)
{
    uint64_t started_us = esp_timer_get_time();
    uint8_t *blob = s_mailbox_blob;
    size_t length = mesh_mailbox_serialize(&s_mailbox, blob, sizeof s_mailbox_blob);
    nvs_handle_t h = 0;
    bool ok = length && nvs_open("meshroom", NVS_READWRITE, &h) == ESP_OK;
    if (ok) {
        ok = nvs_set_blob(h, "mailbox", blob, length) == ESP_OK && nvs_commit(h) == ESP_OK;
        nvs_close(h);
    }
    mesh_web_set_queue_persist_failed(!ok);
    if (ok) {
        unsigned added = s_mailbox_pending;
        s_mailbox_dirty = false;
        s_mailbox_pending = 0;
        /* On target: a burst must show one write covering several new messages,
         * and the radio stack free figure is measured right after the blob work. */
        printf("[MAILBOX] Wrote %u held, %u new, %u ms; radio stack high-water %u B\n",
               mesh_mailbox_count(&s_mailbox), added,
               (unsigned)((esp_timer_get_time() - started_us) / 1000),
               (unsigned)uxTaskGetStackHighWaterMark(NULL));
    } else {
        printf("[MAILBOX] Could not persist the mailbox\n");
    }
}

#define RADIO_TASK_STACK 4096

/* High-water is a minimum, so one line a minute is enough to see the low point
 * with or without a burst. */
/* Cheap enough to sample every loop: four entries and two stores. Saving only
 * when an age actually moved keeps a queue that never changes off the flash. */
static void outbox_maintain(void)
{
    uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    if (mesh_outbox_age_refresh(&s_outbox, now_ms)) outbox_save();
    uint32_t oldest_ms = 0;
    unsigned stale = mesh_outbox_stale(&s_outbox, now_ms, &oldest_ms);
    mesh_web_set_outbox_stale(stale, stale ? (unsigned)(oldest_ms / 3600000u) : 0u);
}

static void radio_stack_report(void)
{
    static uint32_t last_ms;
    uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    if (now_ms - last_ms < 60000) return;
    last_ms = now_ms;
    printf("[STACK] radio high-water %u B free of %u\n",
           (unsigned)uxTaskGetStackHighWaterMark(NULL), (unsigned)RADIO_TASK_STACK);
}

/* A DM lands on almost every RX frame, so the blob write is debounced to one
 * per MESH_MAILBOX_FLUSH_MS rather than one per message.
 * shortcut: a power cut inside that window loses the received copy, upgrade to a
 * write-through diary if mail must survive an immediate cut. The sender still
 * holds the message queued and replays it, so the loss is recoverable. */
#define MESH_MAILBOX_FLUSH_MS 2000u

static void mailbox_changed(void)
{
    if (!s_mailbox_dirty) s_mailbox_dirty_ms = (uint32_t)(esp_timer_get_time() / 1000);
    s_mailbox_dirty = true;
    ++s_mailbox_pending;
    mesh_web_set_mailbox_held(mesh_mailbox_count(&s_mailbox));
}

static void mailbox_flush(void)
{
    if (!s_mailbox_dirty) return;
    if ((uint32_t)(esp_timer_get_time() / 1000) - s_mailbox_dirty_ms < MESH_MAILBOX_FLUSH_MS) return;
    mailbox_save();
}

/* Expiry is measured against uptime, so a saved deadline means nothing after a
 * reboot. Reloading therefore re-arms each lifetime instead of treating the old
 * absolute value as expired: uncertain time never deletes mail. The mailbox is
 * slot-bounded, so a node that reboots often holds at most eight messages, not
 * an unbounded backlog. */
static void mailbox_load(void)
{
    uint8_t *blob = s_mailbox_blob;
    size_t length = sizeof s_mailbox_blob;
    nvs_handle_t h = 0;
    mesh_mailbox_init(&s_mailbox);
    if (nvs_open("meshroom", NVS_READONLY, &h) != ESP_OK) return;
    if (nvs_get_blob(h, "mailbox", blob, &length) == ESP_OK &&
        mesh_mailbox_load(&s_mailbox, blob, length)) {
        uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
        for (unsigned i = 0; i < MESH_MAILBOX_SLOTS; ++i) {
            mesh_mailbox_entry_t *e = &s_mailbox.entries[i];
            if (e->used) e->expires_ms = now_ms + MESH_MAILBOX_DEFAULT_LIFETIME_MS;
        }
    }
    nvs_close(h);
    mesh_web_set_mailbox_held(mesh_mailbox_count(&s_mailbox));
    if (mesh_mailbox_count(&s_mailbox))
        printf("[MAILBOX] %u message(s) held for this node\n",
               mesh_mailbox_count(&s_mailbox));
}

/* Drops mail past its lifetime and persists the result. */
static void mailbox_maintain(void)
{
    unsigned before = mesh_mailbox_count(&s_mailbox);
    if (!before) return;
    mesh_mailbox_expire(&s_mailbox, (uint32_t)(esp_timer_get_time() / 1000));
    unsigned after = mesh_mailbox_count(&s_mailbox);
    if (after == before) return;
    printf("[MAILBOX] Dropped %u expired message(s)\n", before - after);
    mesh_web_set_mailbox_held(after);
    mailbox_save();
}

/* One mailbox control frame: a query to a destination, or its answer back. */
static bool queue_mailbox_frame(uint16_t to_node, uint8_t op, uint16_t sender_node,
                                uint32_t message_id)
{
    if (!to_node) return false;
    uint64_t seq = take_counter(&s_seq_block, "seq_next");
    uint64_t nonce = seq ? take_counter(&s_nonce_block, "nonce_next") : 0;
    if (!seq || !nonce) return false;
    mesh_v3_frame_t frame = { .type = MESH_TYPE_MAILBOX, .destination_node = to_node,
        .origin_node = s_self_node, .origin_seq = seq,
        .origin_hop_limit = MESH_V3_MAX_HOP_LIMIT, .remaining_hops = MESH_V3_MAX_HOP_LIMIT,
        .tx_node = s_self_node, .nonce_prefix = s_nonce_prefix, .nonce_counter = nonce,
        .payload_length = MESH_MAILBOX_QUERY_SIZE };
    if (!mesh_v3_mailbox_encode(op, sender_node, message_id, frame.payload)) return false;
    tx_item_t item = { .type = MESH_TYPE_MAILBOX };
    size_t length = 0;
    if (!mesh_node_seal(&s_key, &frame, item.bytes, sizeof item.bytes, &length)) return false;
    item.length = (uint16_t)length;
    if (xQueueSend(s_tx_control_queue, &item, 0) != pdTRUE) { ++s_tx_control_overflows; return false; }
    return true;
}

/* Destinations already asked while they were in range. RAM only: after a reboot
 * every queue entry gets asked again, which is the point. A query sent at boot
 * never answers if the peer is away, so it is not recorded here. */
static uint16_t s_queried_node[MESH_OUTBOX_SLOTS];
static unsigned s_queried_count;

/* Asks one node whether the mail queued for it already arrived. True when a
 * query went out now, so the caller waits for the answer instead of replaying;
 * false when the node was asked before or holds nothing we could name.
 * record is true only when the node was just heard, so the answer can come. */
static bool outbox_query_node(uint16_t node, bool record)
{
    for (unsigned i = 0; i < s_queried_count; ++i)
        if (s_queried_node[i] == node) return false;
    mesh_outbox_entry_t entries[MESH_OUTBOX_SLOTS];
    size_t count = mesh_outbox_snapshot(&s_outbox, entries, MESH_OUTBOX_SLOTS);
    bool asked = false;
    for (size_t i = 0; i < count; ++i)
        if (entries[i].node == node && entries[i].message_id &&
            queue_mailbox_frame(node, MESH_MAILBOX_OP_QUERY, s_self_node,
                                entries[i].message_id)) asked = true;
    if (!asked) return false;
    /* Full: forget the oldest mark, which costs one repeated query rather than
     * a node whose replay is blocked for the rest of the boot. */
    if (record) {
        if (s_queried_count == MESH_OUTBOX_SLOTS) {
            memmove(&s_queried_node[0], &s_queried_node[1],
                    sizeof s_queried_node[0] * (MESH_OUTBOX_SLOTS - 1));
            --s_queried_count;
        }
        s_queried_node[s_queried_count++] = node;
    }
    printf("[OUTBOX] Asked node %u whether its queued mail already arrived\n", (unsigned)node);
    return true;
}

/* Startup query: same question for every node holding mail of ours. A PRESENT
 * answer removes the entry, so a message that landed is never replayed. */
static void outbox_query_pending(void)
{
    mesh_outbox_entry_t entries[MESH_OUTBOX_SLOTS];
    size_t count = mesh_outbox_snapshot(&s_outbox, entries, MESH_OUTBOX_SLOTS);
    for (size_t i = 0; i < count; ++i) (void)outbox_query_node(entries[i].node, false);
}

/* Replays the manager is still tracking for an ACK. Its ACK clears the queued
 * entry and its expiry backs the entry off, so a replay that never lands is not
 * dropped as if it had been delivered. */
#define MESH_REPLAY_HOLD_MS 20000u   /* covers the three ACK windows: 2 + 4 + 8 s */
static struct { uint32_t seq; uint16_t node; uint32_t id; } s_replays[MESH_OUTBOX_SLOTS];

static void replay_track(uint32_t seq, uint16_t node, uint32_t id)
{
    for (unsigned i = 0; i < MESH_OUTBOX_SLOTS; ++i) {
        if (s_replays[i].seq) continue;
        s_replays[i].seq = seq;
        s_replays[i].node = node;
        s_replays[i].id = id;
        return;
    }
    /* One live replay per queued entry, so this only happens if the outbox was
     * rewritten underneath us; the oldest pairing is the safest to forget. */
    s_replays[0].seq = seq;
    s_replays[0].node = node;
    s_replays[0].id = id;
}

static bool replay_find(uint32_t seq, unsigned *out)
{
    for (unsigned i = 0; i < MESH_OUTBOX_SLOTS; ++i)
        if (s_replays[i].seq && s_replays[i].seq == seq) { *out = i; return true; }
    return false;
}

/* Resends a queued payload verbatim, so a sealed DM stays sealed. Unlike the
 * original send this reserves a pending slot, so the ACK path can confirm it and
 * the expiry path can fail it; sent_seq names the replay for both.
 * Acquires s_manager_mutex internally: callers must not hold it (handle_received_frame
 * does not; it runs in the radio loop with no manager lock). */
static bool transmit_stored(const char *destination, const uint8_t *payload,
                            size_t payload_length, uint32_t *sent_seq)
{
    xSemaphoreTake(s_manager_mutex, portMAX_DELAY);
    if (strcmp(s_node_id, "NODE_UNSET") == 0 || s_self_node == 0 || payload_length == 0 ||
        payload_length > MESH_V3_MAX_PAYLOAD) {
        xSemaphoreGive(s_manager_mutex);
        return false;
    }
    uint64_t seq = take_counter(&s_seq_block, "seq_next");
    uint64_t nonce = seq ? take_counter(&s_nonce_block, "nonce_next") : 0;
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
    tx_item_t item = { .message_id = (uint32_t)seq, .type = MESH_TYPE_DATA, .awaiting_ack = true };
    size_t length = 0;
    bool ok = mesh_node_seal(&s_key, &frame, item.bytes, sizeof item.bytes, &length);
    item.length = (uint16_t)length;
    if (ok) ok = xQueueSend(s_data_queue, &item, 0) == pdTRUE;
    if (ok) mesh_manager_commit(&s_message_manager, (size_t)slot);
    else mesh_manager_release(&s_message_manager, (size_t)slot);
    xSemaphoreGive(s_manager_mutex);
    if (ok && sent_seq) *sent_seq = (uint32_t)seq;
    if (ok) printf("[TX] Replayed a queued message to %s\n", destination);
    return ok;
}

static void mesh_on_tx_done(uint32_t id)
{
    xSemaphoreTake(s_manager_mutex, portMAX_DELAY);
    mesh_manager_tx_done(&s_message_manager, id, (uint64_t)(esp_timer_get_time() / 1000));
    xSemaphoreGive(s_manager_mutex);
}

static void mesh_on_tx_failed(uint32_t id)
{
    xSemaphoreTake(s_manager_mutex, portMAX_DELAY);
    mesh_manager_tx_failed(&s_message_manager, id);
    xSemaphoreGive(s_manager_mutex);
}

static bool queue_ack(uint16_t origin_node, uint64_t origin_seq)
{
    uint64_t seq = take_counter(&s_seq_block, "seq_next");
    uint64_t nonce = seq ? take_counter(&s_nonce_block, "nonce_next") : 0;
    if (!seq || !nonce) return false;
    mesh_v3_frame_t frame = { .type = MESH_TYPE_ACK, .destination_node = origin_node,
        .origin_node = s_self_node, .origin_seq = seq,
        .origin_hop_limit = MESH_V3_MAX_HOP_LIMIT, .remaining_hops = MESH_V3_MAX_HOP_LIMIT,
        .tx_node = s_self_node, .nonce_prefix = s_nonce_prefix, .nonce_counter = nonce,
        .payload_length = MESH_V3_ACK_PAYLOAD_SIZE };
    if (!mesh_v3_ack_encode(origin_node, origin_seq, frame.payload)) return false;
    tx_item_t item = { .message_id = (uint32_t)seq, .type = MESH_TYPE_ACK };
    size_t length = 0;
    if (!mesh_node_seal(&s_key, &frame, item.bytes, sizeof(item.bytes), &length)) return false;
    item.length = (uint16_t)length;
    if (xQueueSend(s_ack_queue, &item, 0) != pdTRUE) { ++s_ack_queue_overflows; printf("[ACK] Queue full; ACK dropped (%u total)\n", (unsigned)s_ack_queue_overflows); return false; }
    printf("[ACK] Queued for %u\n", (unsigned)origin_node);
    return true;
}

/* Live rows for the web task, which cannot touch the radio task's table. */
static size_t neighbours_for_web(mesh_web_neighbour_t *out, size_t capacity)
{
    if (!out || !s_neighbour_mutex) return 0;
    size_t count = 0;
    xSemaphoreTake(s_neighbour_mutex, portMAX_DELAY);
    for (size_t i = 0; i < MESH_NEIGHBOUR_LIMIT && count < capacity; ++i) {
        const mesh_neighbour_t *nb = &s_neighbours.entries[i];
        if (!nb->used || nb->missed >= MESH_NEIGHBOUR_MISSED_DOWN) continue;
        mesh_web_neighbour_t row = { .node = nb->node, .rssi_dbm = nb->rssi_dbm,
            .bars = mesh_signal_bars(nb->rssi_dbm), .two_way = nb->two_way };
        bool verified = false;
        if (mesh_identity_user(&s_identity, nb->node, (uint32_t)(esp_timer_get_time() / 1000),
                               &verified, row.user, sizeof row.user))
            row.identity_verified = verified;
        out[count++] = row;
    }
    xSemaphoreGive(s_neighbour_mutex);
    return count;
}

/* HELLO beacon: one hop, broadcast, listing the neighbours heard recently.
 * It carries no manager slot, so it goes on the control queue. */
static void queue_hello(void)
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
    uint64_t seq = payload_length ? take_counter(&s_seq_block, "seq_next") : 0;
    uint64_t nonce = seq ? take_counter(&s_nonce_block, "nonce_next") : 0;
    if (!payload_length || !seq || !nonce) return;

    mesh_v3_frame_t frame = { .type = MESH_TYPE_HELLO, .flags = MESH_V3_FLAG_BROADCAST,
        .destination_node = 0, .origin_node = s_self_node, .origin_seq = seq,
        .origin_hop_limit = 1, .remaining_hops = 1, .tx_node = s_self_node,
        .nonce_prefix = s_nonce_prefix, .nonce_counter = nonce,
        .payload_length = (uint8_t)payload_length };
    memcpy(frame.payload, payload, payload_length);
    tx_item_t item = { .type = MESH_TYPE_HELLO };
    size_t length = 0;
    if (!mesh_node_seal(&s_key, &frame, item.bytes, sizeof item.bytes, &length)) return;
    item.length = (uint16_t)length;
    if (xQueueSend(s_tx_control_queue, &item, 0) != pdTRUE) ++s_tx_control_overflows;
}

/* Peers pin the first key they see per node; a later record signed with a
 * different key is refused until an operator clears the pin. */
static bool pin_read(uint16_t node, uint8_t out[MESH_CRYPTO_PUBKEY_SIZE])
{
    nvs_handle_t h = 0;
    if (nvs_open("meshroom", NVS_READONLY, &h) != ESP_OK) return false;
    char key[12]; snprintf(key, sizeof key, "pk%u", (unsigned)node);
    size_t n = MESH_CRYPTO_PUBKEY_SIZE;
    bool ok = nvs_get_blob(h, key, out, &n) == ESP_OK && n == MESH_CRYPTO_PUBKEY_SIZE;
    nvs_close(h);
    return ok;
}
static bool pin_write(uint16_t node, const uint8_t pub[MESH_CRYPTO_PUBKEY_SIZE])
{
    nvs_handle_t h = 0;
    if (nvs_open("meshroom", NVS_READWRITE, &h) != ESP_OK) return false;
    char key[12]; snprintf(key, sizeof key, "pk%u", (unsigned)node);
    bool ok = nvs_set_blob(h, key, pub, MESH_CRYPTO_PUBKEY_SIZE) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}
static bool pin_forget(uint16_t node)
{
    nvs_handle_t h = 0;
    if (nvs_open("meshroom", NVS_READWRITE, &h) != ESP_OK) return false;
    char key[12]; snprintf(key, sizeof key, "pk%u", (unsigned)node);
    esp_err_t e = nvs_erase_key(h, key);
    (void)nvs_commit(h);
    nvs_close(h);
    return e == ESP_OK;
}

static void identity_key_load(void)
{
    nvs_handle_t h = 0;
    size_t n = sizeof s_id_priv;
    bool stored = false;
    if (nvs_open("meshroom", NVS_READWRITE, &h) == ESP_OK) {
        stored = nvs_get_blob(h, "id_priv", s_id_priv, &n) == ESP_OK && n == sizeof s_id_priv;
        if (!stored) {
            for (size_t i = 0; i < sizeof s_id_priv; i += 4) {
                uint32_t random = esp_random();
                memcpy(s_id_priv + i, &random, 4);
            }
            stored = nvs_set_blob(h, "id_priv", s_id_priv, sizeof s_id_priv) == ESP_OK &&
                     nvs_commit(h) == ESP_OK;
        }
        nvs_close(h);
    }
    s_id_ready = stored && mesh_crypto_identity_public(s_id_priv, s_id_pub);
    if (!s_id_ready) {
        printf("[IDENTITY] Signing key unavailable; records stay unsigned and are not addressable.\n");
        return;
    }
    mesh_crypto_key_t head = { 0 };
    memcpy(head.bytes, s_id_pub, sizeof head.bytes);
    char fingerprint[9] = "????????";
    (void)mesh_crypto_key_fingerprint(&head, fingerprint);
    printf("[IDENTITY] Signing key %s%s\n", fingerprint, stored ? "" : " (newly generated)");
}

/* Announces one local account so peers can address user@node. One frame per
 * account, broadcast one hop, priced from the control bucket. */
static bool queue_identity(const char *user)
{
    uint8_t payload[MESH_V3_MAX_PAYLOAD], message[64], signature[MESH_CRYPTO_SIG_SIZE];
    size_t payload_length = 0, message_length = 0;
    uint32_t issued = (uint32_t)(esp_timer_get_time() / 1000000);
    /* Without a signing key the record could never be pinned, so sending one
     * would only add noise. */
    if (!s_id_ready ||
        !mesh_identity_signed_bytes(s_self_node, user, strlen(user), issued, message,
                                    sizeof message, &message_length) ||
        !mesh_crypto_identity_sign(s_id_priv, message, message_length, signature) ||
        !mesh_v3_identity_encode_signed(s_self_node, user, issued, s_id_pub, signature, payload,
                                        sizeof payload, &payload_length)) return false;
    uint64_t seq = take_counter(&s_seq_block, "seq_next");
    uint64_t nonce = seq ? take_counter(&s_nonce_block, "nonce_next") : 0;
    if (!seq || !nonce) return false;
    mesh_v3_frame_t frame = { .type = MESH_TYPE_IDENTITY, .flags = MESH_V3_FLAG_BROADCAST,
        .destination_node = 0, .origin_node = s_self_node, .origin_seq = seq,
        .origin_hop_limit = 1, .remaining_hops = 1, .tx_node = s_self_node,
        .nonce_prefix = s_nonce_prefix, .nonce_counter = nonce,
        .payload_length = (uint8_t)payload_length };
    memcpy(frame.payload, payload, payload_length);
    tx_item_t item = { .type = MESH_TYPE_IDENTITY };
    size_t length = 0;
    if (!mesh_node_seal(&s_key, &frame, item.bytes, sizeof item.bytes, &length)) return false;
    item.length = (uint16_t)length;
    return xQueueSend(s_tx_control_queue, &item, 0) == pdTRUE;
}

static void announce_identity(void)
{
    char names[MESH_WEB_ACCOUNTS_MAX][MESH_V3_MAX_TO_BYTES + 1];
    unsigned count = mesh_web_enabled_accounts(names, MESH_WEB_ACCOUNTS_MAX);
    for (unsigned i = 0; i < count; ++i) (void)queue_identity(names[i]);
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
            uint16_t node = s_replays[replay].node;
            uint32_t id = s_replays[replay].id;
            s_replays[replay].seq = 0;
            if (mesh_outbox_drop(&s_outbox, node, id)) {
                s_waiting_retry = mesh_outbox_count(&s_outbox);
                mesh_web_set_waiting_retry(s_waiting_retry);
                outbox_save();
                printf("[OUTBOX] Replay to node %u confirmed; queue entry cleared\n",
                       (unsigned)node);
            }
        }
    }
}

static bool enqueue_relay(mesh_v3_frame_t *frame, uint32_t delay_ms)
{
    uint64_t nonce = take_counter(&s_nonce_block, "nonce_next");
    if (!nonce || !mesh_relay_forward(frame, s_self_node)) return false;
    frame->nonce_prefix = s_nonce_prefix;
    frame->nonce_counter = nonce;
    tx_item_t item = { .type = frame->type,
        .due_ms = (uint64_t)(esp_timer_get_time() / 1000) + delay_ms };
    size_t length = 0;
    if (!mesh_node_seal(&s_key, frame, item.bytes, sizeof(item.bytes), &length)) return false;
    item.length = (uint16_t)length;
    if (xQueueSend(s_relay_queue, &item, 0) != pdTRUE) { ++s_relay_drops; return false; }
    return true;
}

/* ============================================================
 * RECEIVED MESSAGE HANDLING
 * ============================================================ */

static void deliver_message(uint16_t origin, uint16_t destination, mesh_data_view_t *message)
{
    char source[6], destination_id[6];
    char name[MESH_V3_MAX_NAME_BYTES + 1], text[MESH_V3_MAX_TEXT_BYTES + 1];
    node_string(origin, source);
    if (destination) node_string(destination, destination_id);
    else snprintf(destination_id, sizeof(destination_id), "%s", MESH_BROADCAST_ID);
    memcpy(name, message->name, message->name_length); name[message->name_length] = 0;
    memcpy(text, message->text, message->text_length); text[message->text_length] = 0;
    char to[MESH_V3_MAX_TO_BYTES + 1] = "";
    if (message->to && message->to_length) {
        memcpy(to, message->to, message->to_length); to[message->to_length] = 0;
    }
    mesh_web_incoming(source, destination_id, to, name, text);
}

static bool hold_envelope(uint16_t node, const uint8_t *payload, size_t length)
{
    if (!mesh_hold_add(&s_hold, node, payload, length, (uint32_t)(esp_timer_get_time() / 1000)))
        return false;
    printf("[RX] Sealed message from node %u held; waiting for its identity record\n",
           (unsigned)node);
    return true;
}

/* The sender's pin just landed: the envelopes that were waiting on it open now. */
static void release_held(uint16_t node)
{
    uint8_t payload[MESH_V3_MAX_PAYLOAD], plaintext[MESH_V3_MAX_PAYLOAD];
    mesh_data_view_t message;
    size_t length = 0;
    while (mesh_hold_take(&s_hold, node, (uint32_t)(esp_timer_get_time() / 1000), payload,
                          sizeof payload, &length)) {
        if (open_sealed_dm(node, payload, length, &message, plaintext, sizeof plaintext, NULL, 0) == DM_OPENED) {
            deliver_message(node, s_self_node, &message);
            printf("[RX] Delivered a held sealed message from node %u\n", (unsigned)node);
        } else {
            printf("[RX] Held sealed message from node %u still cannot be opened; dropped\n",
                   (unsigned)node);
        }
    }
}

static void handle_received_frame(const uint8_t *bytes, size_t length, int rssi_dbm)
{
    static uint32_t malformed_count, unauthenticated_count, replay_count, duplicate_count, accepted_count;
    if (length == 0 || length > MESH_V3_MAX_FRAME) return;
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

    /* Any authenticated frame is a sign of life; the radio reports RSSI only. */
    if (frame.origin_node != 0 && frame.origin_node != s_self_node) {
        xSemaphoreTake(s_neighbour_mutex, portMAX_DELAY);
        (void)mesh_neighbour_observe(&s_neighbours, frame.origin_node, rssi_dbm, 0,
                                     (uint32_t)(esp_timer_get_time() / 1000));
        xSemaphoreGive(s_neighbour_mutex);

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
        uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
        if (!outbox_query_node(frame.origin_node, true) &&
            mesh_outbox_take(&s_outbox, frame.origin_node, now_ms, queued, sizeof queued,
                             &queued_length, &queued_id)) {
            char queued_destination[6];
            node_string(frame.origin_node, queued_destination);
            uint32_t replay_seq = 0;
            if (transmit_stored(queued_destination, queued, queued_length, &replay_seq)) {
                /* The entry stays queued: its ACK clears it, its expiry backs it
                 * off. The hold keeps it out of the replay path meanwhile. */
                replay_track(replay_seq, frame.origin_node, queued_id);
                (void)mesh_outbox_hold(&s_outbox, frame.origin_node, queued_id,
                                       now_ms + MESH_REPLAY_HOLD_MS);
            } else if (mesh_outbox_backoff(&s_outbox, frame.origin_node, queued_id, now_ms)) {
                printf("[OUTBOX] Gave up on message %u to node %u after %u replays\n",
                       (unsigned)queued_id, (unsigned)frame.origin_node,
                       (unsigned)MESH_OUTBOX_MAX_REPLAYS);
            }
            s_waiting_retry = mesh_outbox_count(&s_outbox);
            mesh_web_set_waiting_retry(s_waiting_retry);
            outbox_save();
        }
    }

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
        if (frame.type == MESH_TYPE_ACK) {
            uint16_t origin_node = 0; uint64_t origin_seq = 0;
            if (mesh_v3_ack_decode(frame.payload, frame.payload_length, &origin_node, &origin_seq) &&
                origin_node == s_self_node)
                mesh_on_ack((uint32_t)origin_seq, frame.origin_node);
        } else if (frame.type == MESH_TYPE_IDENTITY) {
            mesh_identity_view_t identity;
            if (mesh_v3_identity_decode(frame.payload, frame.payload_length, &identity)) {
                char user[MESH_V3_MAX_TO_BYTES + 1];
                memcpy(user, identity.user, identity.user_length); user[identity.user_length] = 0;
                bool verified = false, pinned_now = false;
                /* A record may only speak for the node that transmitted it. */
                if (identity.node == frame.origin_node) {
                    uint8_t message[64], pinned[MESH_CRYPTO_PUBKEY_SIZE];
                    size_t message_length = 0;
                    if (mesh_identity_signed_bytes(identity.node, user, identity.user_length,
                            identity.issued, message, sizeof message, &message_length) &&
                        mesh_crypto_identity_verify(identity.pubkey, message, message_length,
                                                    identity.signature)) {
                        if (!pin_read(identity.node, pinned)) pinned_now = verified = pin_write(identity.node, identity.pubkey);
                        else if (memcmp(pinned, identity.pubkey, sizeof pinned) == 0) verified = true;
                        else printf("[SECURITY] Node %u signed as a different key; record ignored (identity forget %u to re-pin)\n",
                                    (unsigned)identity.node, (unsigned)identity.node);
                    }
                }
                xSemaphoreTake(s_neighbour_mutex, portMAX_DELAY);
                (void)mesh_identity_observe(&s_identity, frame.origin_node, user,
                    identity.user_length, verified, (uint32_t)(esp_timer_get_time() / 1000));
                xSemaphoreGive(s_neighbour_mutex);
                printf("[RX] Node %u serves account %s%s\n", (unsigned)frame.origin_node, user,
                       verified ? "" : " (unverified)");
                if (pinned_now) release_held(identity.node);
            }
        } else if (frame.type == MESH_TYPE_HELLO) {
            /* Being listed in a neighbour's HELLO is what proves the link works
             * both ways; hearing its beacon alone only proves one direction. */
            uint16_t listed[MESH_HELLO_MAX_LISTED]; size_t count = 0;
            if (mesh_hello_decode(frame.payload, frame.payload_length, listed,
                                  MESH_HELLO_MAX_LISTED, &count)) {
                xSemaphoreTake(s_neighbour_mutex, portMAX_DELAY);
                for (size_t i = 0; i < count; ++i)
                    if (listed[i] == s_self_node) {
                        mesh_neighbour_mark_two_way(&s_neighbours, frame.origin_node, true);
                        break;
                    }
                xSemaphoreGive(s_neighbour_mutex);
            }
        } else if (frame.type == MESH_TYPE_MAILBOX) {
            uint8_t op = 0; uint16_t sender_node = 0; uint32_t message_id = 0;
            if (mesh_v3_mailbox_decode(frame.payload, frame.payload_length, &op,
                                       &sender_node, &message_id)) {
                if (op == MESH_MAILBOX_OP_QUERY) {
                    /* Only this node may speak for its own mailbox. */
                    if (frame.destination_node == s_self_node) {
                        bool present = mesh_mailbox_has(&s_mailbox, sender_node, message_id);
                        (void)queue_mailbox_frame(frame.origin_node,
                                                  present ? MESH_MAILBOX_OP_PRESENT
                                                          : MESH_MAILBOX_OP_ABSENT,
                                                  sender_node, message_id);
                        printf("[MAILBOX] Query from node %u for message %u: %s\n",
                               (unsigned)sender_node, (unsigned)message_id,
                               present ? "held" : "absent");
                    }
                } else if (sender_node == s_self_node) {
                    /* An answer to our startup query. PRESENT means the retry is
                     * pointless, so the entry goes; anything else keeps it. */
                    if (op == MESH_MAILBOX_OP_PRESENT) {
                        if (mesh_outbox_drop(&s_outbox, frame.origin_node, message_id)) {
                            s_waiting_retry = mesh_outbox_count(&s_outbox);
                            mesh_web_set_waiting_retry(s_waiting_retry);
                            outbox_save();
                            printf("[OUTBOX] Node %u already holds message %u; retry dropped\n",
                                   (unsigned)frame.origin_node, (unsigned)message_id);
                        }
                    } else {
                        printf("[OUTBOX] Node %u does not hold message %u; it stays queued\n",
                               (unsigned)frame.origin_node, (unsigned)message_id);
                    }
                }
            }
        } else if (frame.type == MESH_TYPE_ROUTE) {
            /* Route records are no longer consumed here; the mesh_route module
             * and its host tests remain available for a future routing pass. */
        } else {
            mesh_data_view_t message;
            uint8_t plaintext[MESH_V3_MAX_PAYLOAD];
            dm_open_result_t opened = DM_NOT_SEALED;
            bool readable = mesh_v3_payload_decode(frame.payload, frame.payload_length, &message);
            if (!readable) {
                opened = open_sealed_dm(frame.origin_node, frame.payload, frame.payload_length,
                                        &message, plaintext, sizeof plaintext, message.to && message.to_length ? message.to : NULL, frame.flags);
                readable = opened == DM_OPENED;
            }
            if (readable) {
                deliver_message(frame.origin_node, frame.destination_node, &message);
                /* Keep a copy for this node's own accounts. Relayed mail is not
                 * ours to hold: the destination keeps its own mailbox. The
                 * sealed payload is stored verbatim, so the copy stays sealed. */
                if (frame.destination_node == s_self_node) {
                    char account[MESH_V3_MAX_TO_BYTES + 1] = "";
                    if (message.to && message.to_length) {
                        memcpy(account, message.to, message.to_length);
                        account[message.to_length] = 0;
                    }
                    if (mesh_mailbox_add(&s_mailbox, frame.origin_node, account,
                                         (uint32_t)frame.origin_seq, frame.payload,
                                         frame.payload_length,
                                         (uint32_t)(esp_timer_get_time() / 1000), 0))
                        mailbox_changed();
                }
                if (((++accepted_count) & 63U) == 1U)
                    printf("[RX] %u messages accepted; last from %u (%s), RSSI %d dBm\n",
                           (unsigned)accepted_count, (unsigned)frame.origin_node,
                           opened == DM_OPENED ? "sealed" : "clear", rssi_dbm);
            } else if (opened != DM_UNOPENABLE ||
                       !hold_envelope(frame.origin_node, frame.payload, frame.payload_length)) {
                printf("[RX] Message from node %u dropped: %s\n", (unsigned)frame.origin_node,
                       opened == DM_UNOPENABLE ? "sealed, could not be opened" : "unreadable payload");
            }
        }
    }
    if (result.acknowledge) queue_ack(frame.origin_node, frame.origin_seq);
    if (result.relay) enqueue_relay(&frame, result.delay_ms);
}

/* ============================================================
 * SERIAL COMMAND HELPERS
 * ============================================================ */

static bool valid_node_id(const char *id)
{
    return mesh_node_id_numeric_valid(id);
}

static void print_help(void)
{
    printf("\nMeshRoom Serial Commands\n");
    printf("-------------------------\n");
    printf("help                         Show this help\n");
    printf("id 1234                      (Configured identity is read-only)\n");
    printf("status                       Show radio/node status\n");
    printf("storage clear-gap            Clear handled persistence-gap marker\n");
    printf("key set <64 hex>             Store a shared key, then reboot\n");
    printf("neighbours                   List nodes heard and their RSSI\n");
    printf("identity                     Show the signing key in use\n");
    printf("identity forget <node>       Drop a peer's pinned key so it re-pins\n");
    printf("radio                        Show frequency and TX power\n");
    printf("radio freq <hz>              Store a frequency, then reboot\n");
    printf("radio power <dbm>            Store a TX power, then reboot\n");
    printf("send 2345 Hello there       Send a direct message\n");
    printf("send * Broadcast test        Broadcast a message\n");
    printf("\n");
}

static void enqueue_command(const serial_command_t *command)
{
    if (s_command_queue == NULL ||
        xQueueSend(
            s_command_queue,
            command,
            pdMS_TO_TICKS(100)
        ) != pdTRUE) {

        printf("[ERROR] Command queue is full.\n");
    }
}

/* ============================================================
 * SERIAL MONITOR TASK
 * ============================================================ */

static esp_err_t serial_uart_init(void)
{
    /*
     * Reuse UART0's driver if ESP-IDF already installed it for the console.
     * Otherwise install an RX driver so the CLI can read bytes directly.
     */
    if (uart_is_driver_installed(SERIAL_UART_NUM)) {
        return ESP_OK;
    }

    return uart_driver_install(
        SERIAL_UART_NUM,
        SERIAL_UART_RX_BUFFER_SIZE,
        0,
        0,
        NULL,
        0
    );
}

static bool radio_settings_store(const mesh_radio_settings_t *settings)
{
    nvs_handle_t h = 0;
    if (nvs_open("meshroom", NVS_READWRITE, &h) != ESP_OK) return false;
    bool ok = nvs_set_u32(h, "radio_freq", settings->frequency_hz) == ESP_OK &&
              nvs_set_u8(h, "radio_power", settings->power_dbm) == ESP_OK &&
              nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

static void process_serial_line(char *line)
{
    char verb[16] = {0};
    /* Wide enough for a 64-hex-char key as well as a node id. */
    char argument[MESH_CRYPTO_KEY_SIZE * 2 + 1] = {0};
    char text[SERIAL_LINE_LENGTH] = {0};

    int fields = sscanf(
        line,
        "%15s %64s %255[^\r\n]",
        verb,
        argument,
        text
    );

    if (fields < 1) {
        return;
    }

    if (strcasecmp(verb, "help") == 0) {
        print_help();
        return;
    }

    if (strcasecmp(verb, "status") == 0) {
        serial_command_t command = {
            .type = CMD_STATUS
        };
        enqueue_command(&command);
        return;
    }

    if (strcasecmp(verb, "neighbours") == 0) {
        /* Printed by radio_task: the table belongs to it. */
        serial_command_t command = { .type = CMD_NEIGHBOURS };
        enqueue_command(&command);
        return;
    }

    if (strcasecmp(verb, "radio") == 0) {
        mesh_radio_settings_t cfg;
        if (!mesh_radio_settings(&cfg)) {
            printf("[RADIO] Settings unavailable before the radio starts.\n");
            return;
        }
        if (fields == 1) {
            printf("[RADIO] Frequency %u Hz, power %u dBm, SF7/BW125 fixed.\n",
                (unsigned)cfg.frequency_hz, (unsigned)cfg.power_dbm);
            return;
        }
        char *end = NULL;
        unsigned long value = fields >= 3 ? strtoul(text, &end, 10) : 0;
        bool is_freq = strcasecmp(argument, "freq") == 0, is_power = strcasecmp(argument, "power") == 0;
        if (!(is_freq || is_power) || !end || *end || value == 0 || value > 0xFFFFFFFFUL) {
            printf("[RADIO] Use: radio freq <%u-%u> | radio power <%u-%u>.\n",
                (unsigned)MESH_RADIO_FREQ_MIN, (unsigned)MESH_RADIO_FREQ_MAX,
                MESH_RADIO_POWER_MIN, MESH_RADIO_POWER_MAX);
            return;
        }
        mesh_radio_settings_t next = cfg;
        if (is_freq) next.frequency_hz = (uint32_t)value;
        else next.power_dbm = (uint8_t)value;
        if (!mesh_radio_settings_valid(&next)) {
            printf("[RADIO] Refused: frequency %u-%u Hz, power %u-%u dBm.\n",
                (unsigned)MESH_RADIO_FREQ_MIN, (unsigned)MESH_RADIO_FREQ_MAX,
                MESH_RADIO_POWER_MIN, MESH_RADIO_POWER_MAX);
            return;
        }
        if (!radio_settings_store(&next)) {
            printf("[RADIO] Store failed; keeping the current settings.\n");
            return;
        }
        printf("[RADIO] Stored %u Hz / %u dBm. Reboot to apply.\n",
            (unsigned)next.frequency_hz, (unsigned)next.power_dbm);
        return;
    }

    if (strcasecmp(verb, "identity") == 0) {
        if (fields >= 3 && strcasecmp(argument, "forget") == 0) {
            unsigned long node = strtoul(text, NULL, 10);
            if (node < 1 || node > 9999) {
                printf("[IDENTITY] Use: identity forget <node 1-9999>.\n");
                return;
            }
            if (pin_forget((uint16_t)node))
                printf("[IDENTITY] Pin cleared; node %u re-pins on its next signed record.\n", (unsigned)node);
            else
                printf("[IDENTITY] No pin stored for node %u.\n", (unsigned)node);
            return;
        }
        char fingerprint[9] = "????????";
        if (s_id_ready) {
            mesh_crypto_key_t head = { 0 };
            memcpy(head.bytes, s_id_pub, sizeof head.bytes);
            (void)mesh_crypto_key_fingerprint(&head, fingerprint);
        }
        printf("[IDENTITY] Signing key %s (%s).\n", fingerprint,
               s_id_ready ? "ECDSA P-256, generated on this node" : "unsigned records only");
        return;
    }

    if (strcasecmp(verb, "key") == 0) {
        mesh_crypto_key_t key;
        if (fields >= 3 && strcasecmp(argument, "set") == 0 && key_from_hex(text, &key)) {
            if (!keys_store_and_restart(&key))
                printf("[CRYPTO] Store failed; keeping the current key.\n");
        } else {
            printf("[CRYPTO] Use: key set <64 hex chars>.\n");
            printf("[CRYPTO] Generate one on a host: openssl rand -hex 32\n");
        }
        return;
    }

    if (strcasecmp(verb, "storage") == 0) {
        if (fields == 2 && strcmp(argument, "clear-gap") == 0 && mesh_storage_clear_gap(2000) == ESP_OK)
            printf("[STORAGE] Persistence gap marker cleared.\n");
        else
            printf("[STORAGE] Gap clear failed; ensure the gap was handled and storage is healthy.\n");
        return;
    }

    if (strcasecmp(verb, "id") == 0) {
        if (fields < 2 || !valid_node_id(argument)) {
            printf("[ERROR] Node ID must be numeric, 1 to 9999, with no leading zeros.\n");
            return;
        }
        printf("[ERROR] Node ID is read-only after setup; erase NVS intentionally to run setup again.\n");
        return;
    }

    if (strcasecmp(verb, "send") == 0) {
        char destination[MESH_NODE_ID_LEN + 1] = {0}, to[MESH_V3_MAX_TO_BYTES + 1] = {0};
        bool valid_destination =
            mesh_recipient_split(argument, destination, to) &&
            ((strcmp(destination, "*") == 0) || valid_node_id(destination));

        if (fields < 3 || !valid_destination || text[0] == '\0') {
            printf("[ERROR] Use: send 2345 Your message\n");
            printf("[ERROR] Or:  send alice@2345 Your message\n");
            printf("[ERROR] Or:  send * Broadcast message\n");
            return;
        }

        size_t max_bytes=mesh_web_max_message_bytes();
        if (strlen(text) > max_bytes) {
            printf("[TX] Send rejected: message exceeds %u UTF-8 bytes for this Display Name.\n", (unsigned)max_bytes);
            return;
        }

        char display_name[MESH_MAX_NAME_BYTES+1];mesh_web_copy_name(display_name);
        uint32_t handle=mesh_web_reserve_outbound(destination,to,text,display_name,NULL);
        if(handle==0||handle==UINT32_MAX||handle==UINT32_MAX-1){printf("[TX] Send rejected: local history or status capacity is full.\n");return;}
        if (!mesh_send(destination, to, NULL, (const uint8_t *)text, strlen(text), handle, NULL, NULL)){
            mesh_web_cancel_outbound(handle);
            printf("[TX] Send rejected: check message size, pending slots, and queue capacity.\n");
        }else mesh_web_finalize_outbound(handle);
        return;
    }

    printf("[ERROR] Unknown command. Type help.\n");
}

static void serial_cli_task(void *arg)
{
    (void)arg;

    char line[SERIAL_LINE_LENGTH];
    size_t line_length = 0;
    bool line_overflow = false;
    bool previous_was_cr = false;

    printf("\nMeshRoom LoRa test console ready.\n");
    print_help();
    printf("mesh> ");
    fflush(stdout);

    while (1) {
        uint8_t ch = 0;

        /*
         * Read UART0 directly. A read timeout does not print another prompt.
         * This replaces fgets(stdin), which was returning NULL repeatedly.
         */
        int received = uart_read_bytes(
            SERIAL_UART_NUM,
            &ch,
            1,
            pdMS_TO_TICKS(100)
        );

        if (received <= 0) {
            mesh_memory_log();
            continue;
        }

        /* Handle CR, LF, and CRLF line endings. */
        if (ch == '\r' || ch == '\n') {
            if (ch == '\n' && previous_was_cr) {
                previous_was_cr = false;
                continue;
            }

            previous_was_cr = (ch == '\r');
            putchar('\n');

            if (line_overflow) {
                printf("[ERROR] Command is too long. Maximum %u characters.\n",
                       (unsigned int)(sizeof(line) - 1));
            } else {
                line[line_length] = '\0';
                process_serial_line(line);
            }

            line_length = 0;
            line_overflow = false;

            printf("mesh> ");
            fflush(stdout);
            continue;
        }

        previous_was_cr = false;

        /* Support Backspace and Delete. */
        if (ch == '\b' || ch == 0x7F) {
            if (line_length > 0 && !line_overflow) {
                line_length--;
                printf("\b \b");
                fflush(stdout);
            }
            continue;
        }

        /* Ignore control characters other than line editing. */
        if (ch < 0x20 || ch > 0x7E) {
            continue;
        }

        if (line_length < sizeof(line) - 1) {
            line[line_length++] = (char)ch;
            putchar((int)ch);
            fflush(stdout);
        } else {
            line_overflow = true;
        }
    }
}

/* ============================================================
 * ACK DEADLINE HANDLING
 *
 * A direct message that is never acknowledged must not keep its pending slot.
 * Expiry either re-queues the stored packet or fails it and frees the slot, so
 * the pending table cannot fill up permanently.
 * ============================================================ */

static void mesh_expire_pending(void)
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
                uint16_t node = s_replays[replay].node;
                uint32_t id = s_replays[replay].id;
                s_replays[replay].seq = 0;
                outbox_changed = true;
                if (mesh_outbox_backoff(&s_outbox, node, id, now_ms))
                    printf("[OUTBOX] Gave up on message %u to node %u after %u replays\n",
                           (unsigned)id, (unsigned)node, (unsigned)MESH_OUTBOX_MAX_REPLAYS);
                else
                    printf("[OUTBOX] Replay to node %u went unacknowledged; backing off\n",
                           (unsigned)node);
                s_waiting_retry = mesh_outbox_count(&s_outbox);
                mesh_manager_release(&s_message_manager, expired[i].slot);
                continue;
            }
            if (expired[i].payload_length &&
                mesh_outbox_add_id(&s_outbox, node_number(expired[i].destination),
                                   (uint32_t)expired[i].origin_seq, expired[i].payload,
                                   expired[i].payload_length, (uint32_t)now_ms)) {
                s_waiting_retry = mesh_outbox_count(&s_outbox);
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

        uint64_t nonce = take_counter(&s_nonce_block, "nonce_next");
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
        tx_item_t item = {
            .message_id = expired[i].message_id,
            .local_handle = expired[i].local_handle,
            .type = MESH_TYPE_DATA,
            .awaiting_ack = true
        };

        size_t length = 0;
        if (!mesh_node_seal(&s_key, &frame, item.bytes, sizeof(item.bytes), &length)) {
            printf("[TX] Retry rebuild failed for message ID %u\n", (unsigned)expired[i].message_id);
            mesh_manager_defer(&s_message_manager, expired[i].slot, now_ms);
            continue;
        }
        item.length = (uint16_t)length;

        if (xQueueSend(s_data_queue, &item, 0) != pdTRUE) {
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

/* ============================================================
 * RADIO TASK
 *
 * This task owns the radio after initialization.
 * It initializes and operates the radio, and owns RX duplicate history.
 * ============================================================ */

/* Air time is charged only when the budget allows it; an item that does not
 * fit stays queued and is tried again on a later pass. A send that then fails
 * still costs its credit, which errs toward using less airtime, never more. */
static bool airtime_fits(mesh_airtime_class_t kind, size_t length)
{
    return mesh_airtime_allow(&s_airtime, kind, mesh_airtime_estimate_ms(length),
                              (uint32_t)(esp_timer_get_time() / 1000), NULL);
}

/* Does this frame fit right now? Spends nothing, so selection can look
 * without paying: a queue that cannot be paid for must not block the other. */
static bool airtime_ready(mesh_airtime_class_t kind, size_t length)
{
    return mesh_airtime_wait_ms(&s_airtime, kind, mesh_airtime_estimate_ms(length),
                                (uint32_t)(esp_timer_get_time() / 1000)) == 0;
}

/* /api/send asks this one budget rather than keeping a second of its own. */
static uint32_t web_airtime_wait(uint32_t airtime_ms)
{
    return mesh_airtime_wait_ms(&s_airtime, MESH_AIRTIME_USER, airtime_ms,
                                (uint32_t)(esp_timer_get_time() / 1000));
}

static void radio_task(void *arg)
{
    (void)arg;

    serial_command_t command;

    s_radio_init_result = mesh_radio()->init();
    xSemaphoreGive(s_radio_init_done);
    mesh_web_radio_state(s_radio_init_result == ESP_OK ? "Ready" : "Error", mesh_radio()->version());
    if (s_radio_init_result != ESP_OK) {
        printf("[FATAL] Radio initialization failed.\n");
        vTaskDelete(NULL);
        return;
    }

    char local_id[MESH_NODE_ID_LEN + 1];
    copy_node_id(local_id);
    printf("[READY] Node ID: %s\n", local_id);
    printf("[READY] Waiting for serial commands and LoRa packets.\n");

    /* Shortcut: the first beacon waits one full interval rather than firing at
     * boot, so a reboot loop cannot turn into a beacon storm; upgrade if a
     * joining node must be found faster than 5.5 min. */
    uint32_t hello_due_ms = (uint32_t)(esp_timer_get_time() / 1000) +
                            mesh_hello_delay_ms(esp_random());

    while (1) {
        if (xQueueReceive(s_command_queue, &command, 0) == pdTRUE) {

            switch (command.type) {

                case CMD_STATUS:
                    copy_node_id(local_id);
                    printf("\n[STATUS]\n");
                    printf("  Node ID:  %s\n", local_id);
                    printf("  Radio:    SX127x version 0x%02X\n",
                           mesh_radio()->version());
                    mesh_radio_settings_t cfg;
                    if (mesh_radio_settings(&cfg))
                        printf("  Frequency: %u Hz, %u dBm\n", (unsigned)cfg.frequency_hz, (unsigned)cfg.power_dbm);
                    printf("  LoRa:     SF7 / BW125 / CR4/5\n");
                    printf("  RX mode:  continuous\n\n");
                    printf("  Drops:    data %u, control %u, ack %u, relay %u, ack-tx %u\n",
                           (unsigned)s_tx_data_overflows, (unsigned)s_tx_control_overflows,
                           (unsigned)s_ack_queue_overflows, (unsigned)s_relay_drops,
                           (unsigned)s_ack_tx_failures);
                    printf("  Id clash: %u frames claiming this node from another radio\n",
                           (unsigned)s_identity_clashes);
                    printf("  Neighbours: %u live\n\n",
                           (unsigned)mesh_neighbour_live(&s_neighbours));
                    break;

                case CMD_NEIGHBOURS:
                    printf("[NB] %u live, %u confirmed two-way\n",
                           (unsigned)mesh_neighbour_live(&s_neighbours),
                           (unsigned)mesh_neighbour_two_way(&s_neighbours));
                    for (size_t i = 0; i < MESH_NEIGHBOUR_LIMIT; ++i) {
                        const mesh_neighbour_t *nb = &s_neighbours.entries[i];
                        if (!nb->used) continue;
                        printf("[NB] node %u RSSI %d dBm missed %u%s\n", (unsigned)nb->node,
                               (int)nb->rssi_dbm, (unsigned)nb->missed,
                               nb->two_way ? " two-way" : "");
                    }
                    break;

                default:
                    printf("[ERROR] Unknown internal command.\n");
                    break;
            }
        }

        /* RX handling always precedes nonblocking queue scheduling. */
        uint8_t frame[MESH_MAX_PACKET_SIZE]; size_t frame_length = 0; int rssi_dbm = 0;
        if (mesh_radio()->poll(frame, sizeof frame, &frame_length, &rssi_dbm))
            handle_received_frame(frame, frame_length, rssi_dbm);

        /* Turn expired ACK deadlines into a retry or a released slot. */
        mesh_expire_pending();
        mailbox_maintain();
        mailbox_flush();
        outbox_maintain();
        radio_stack_report();
        xSemaphoreTake(s_neighbour_mutex, portMAX_DELAY);
        mesh_neighbour_tick(&s_neighbours, (uint32_t)(esp_timer_get_time() / 1000));
        xSemaphoreGive(s_neighbour_mutex);

        tx_item_t relay_item;
        if (s_relay_queue && xQueuePeek(s_relay_queue, &relay_item, 0) == pdTRUE &&
            relay_item.due_ms <= (uint64_t)(esp_timer_get_time() / 1000) &&
            airtime_fits(MESH_AIRTIME_CONTROL, relay_item.length) &&
            xQueueReceive(s_relay_queue, &relay_item, 0) == pdTRUE) {
            if (!mesh_radio()->send(relay_item.bytes, relay_item.length)) ++s_relay_drops;
        }

        uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
        if ((int32_t)(now_ms - hello_due_ms) >= 0) {
            queue_hello();
            announce_identity();
            hello_due_ms = now_ms + mesh_hello_delay_ms(esp_random());
        }

        /* A beacon waits behind a due relay but ahead of data: at one frame per
         * 5 minutes of traffic, "behind data" means never, and a node whose
         * beacons stop ages out of every neighbour table. It is priced from the
         * control bucket, and the ACK reserve keeps ACKs out of its way.
         * Control frames own no manager slot, so a send neither completes nor
         * fails a message. */
        tx_item_t control_item;
        if (s_tx_control_queue && xQueuePeek(s_tx_control_queue, &control_item, 0) == pdTRUE &&
            airtime_fits(MESH_AIRTIME_CONTROL, control_item.length) &&
            xQueueReceive(s_tx_control_queue, &control_item, 0) == pdTRUE) {
            if (mesh_radio()->send(control_item.bytes, control_item.length))
                printf("[TX] HELLO beacon sent\n");
            else { ++s_tx_control_overflows; printf("[TX] HELLO beacon failed (%u total)\n", (unsigned)s_tx_control_overflows); }
        }

        tx_item_t item;
        bool have_data = s_data_queue && xQueuePeek(s_data_queue, &item, 0) == pdTRUE &&
                         airtime_ready(MESH_AIRTIME_USER, item.length);
        bool have_ack = s_ack_queue && xQueuePeek(s_ack_queue, &item, 0) == pdTRUE &&
                        airtime_ready(MESH_AIRTIME_ACK, item.length);
        QueueHandle_t selected = NULL;
        /* Count completed ACK attempts, not dequeues; three ACKs bound priority. */
        mesh_tx_kind_t tx_kind = mesh_tx_select(have_data, have_ack, s_consecutive_acks);
        if (tx_kind == MESH_TX_ACK) selected = s_ack_queue;
        else if (tx_kind == MESH_TX_DATA) selected = s_data_queue;
        if (selected && xQueuePeek(selected, &item, 0) == pdTRUE &&
            airtime_fits(item.type == MESH_TYPE_ACK ? MESH_AIRTIME_ACK : MESH_AIRTIME_USER,
                         item.length) &&
            xQueueReceive(selected, &item, 0) == pdTRUE) {
            bool success = mesh_radio()->send(item.bytes, item.length);
            if (item.type == MESH_TYPE_ACK) {
                s_consecutive_acks = mesh_tx_attempt_completed(MESH_TX_ACK, s_consecutive_acks);
                if (success) printf("[TX] ACK transmission completed\n");
                else { ++s_ack_tx_failures; printf("[TX] ACK transmission failed (%u total)\n", (unsigned)s_ack_tx_failures); }
            } else {
                s_consecutive_acks = mesh_tx_attempt_completed(MESH_TX_DATA, s_consecutive_acks);
                if (success) { mesh_on_tx_done(item.message_id); if(item.local_handle)mesh_web_tx_result(item.local_handle,true,item.awaiting_ack); printf("[TX] Radio transmission completed\n"); }
                else { mesh_on_tx_failed(item.message_id); if(item.local_handle)mesh_web_tx_result(item.local_handle,false,item.awaiting_ack); printf("[TX] DATA transmission failed\n"); }
            }
        }
        vTaskDelay(1);
    }
}

/* ============================================================
 * APPLICATION ENTRY POINT
 * ============================================================ */

void app_main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    mesh_memory_init();
    mesh_memory_log();

    esp_err_t uart_result = serial_uart_init();
    if (uart_result != ESP_OK) {
        printf("[FATAL] UART console initialization failed: %s\n",
               esp_err_to_name(uart_result));
        return;
    }

    printf("\n");
    printf("====================================\n");
    printf(" Project MeshRoom - LoRa Test\n");
    printf(" ESP32-S3 + RA-01 SX1278\n");
    printf("====================================\n");

    s_command_queue = xQueueCreate(
        8,
        sizeof(serial_command_t)
    );

    if (s_command_queue == NULL) {
        printf("[FATAL] Could not create command queue.\n");
        return;
    }

    s_data_queue = xQueueCreate(TX_DATA_QUEUE_DEPTH, sizeof(tx_item_t));
    s_ack_queue = xQueueCreate(ACK_QUEUE_DEPTH, sizeof(tx_item_t));
    s_relay_queue = xQueueCreate(RELAY_QUEUE_DEPTH, sizeof(tx_item_t));
    s_tx_control_queue = xQueueCreate(TX_CONTROL_QUEUE_DEPTH, sizeof(tx_item_t));
    s_counter_mutex = xSemaphoreCreateMutex();
    s_radio_init_done = xSemaphoreCreateBinary();
    s_manager_mutex = xSemaphoreCreateMutex();
    s_neighbour_mutex = xSemaphoreCreateMutex();
    mesh_manager_init(&s_message_manager, esp_random());
    if (!s_data_queue || !s_ack_queue || !s_relay_queue || !s_tx_control_queue || !s_radio_init_done ||
        !s_manager_mutex || !s_counter_mutex || !s_neighbour_mutex) {
        printf("[FATAL] Could not create message queues or manager mutex.\n");
        return;
    }

    mesh_boot_state_t boot_state;
    esp_err_t web_result=mesh_web_start(&boot_state,s_node_id,s_display_name);
    if(web_result!=ESP_OK){printf("[FATAL] Web and identity startup failed: %s\n",esp_err_to_name(web_result));return;}
    if(xTaskCreate(reset_button_task,"mesh_reset_button",3072,NULL,4,NULL)!=pdPASS)printf("[WARN] Hardware factory-reset button monitor unavailable.\n");
    if(boot_state!=MESH_BOOT_CONFIGURED){
        printf("[SETUP] Radio remains disabled. Join Project Meshroom - Setup and open http://192.168.4.1\n");
        return;
    }
    s_self_node=node_number(s_node_id);
    keys_load();
    mesh_neighbour_init(&s_neighbours);
    mesh_identity_init(&s_identity);
    mesh_hold_init(&s_hold);
    identity_key_load();
    outbox_load();
    mailbox_load();
    size_t dedup_capacity=MESH_DEDUP_LIMIT;
    s_dedup_entries=heap_caps_malloc(dedup_capacity*sizeof(mesh_dedup_entry_t),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!s_dedup_entries){dedup_capacity=1024;s_dedup_entries=heap_caps_malloc(dedup_capacity*sizeof(mesh_dedup_entry_t),MALLOC_CAP_8BIT);}
    if(!s_dedup_entries){printf("[FATAL] Could not allocate the duplicate cache.\n");return;}
    mesh_node_init(&s_node,s_self_node,&s_key,s_dedup_entries,dedup_capacity);
    printf("[READY] Node %u, duplicate cache %u entries\n",(unsigned)s_self_node,(unsigned)dedup_capacity);
    esp_err_t storage_result=mesh_storage_init(mesh_web_boot_id());
    if(storage_result!=ESP_OK)printf("[WARN] Persistent storage unavailable: %s; LoRa messaging remains enabled.\n",esp_err_to_name(storage_result));
    mesh_web_set_sender(mesh_send);
    announce_identity();
    outbox_query_pending();
    mesh_web_set_neighbours_source(neighbours_for_web);
    mesh_web_set_airtime_source(web_airtime_wait);
    /* shortcut: a fresh boot starts with no airtime credit, so the first message
     * can wait ~16 s; upgrade to a pre-filled bucket if boot-time sends matter,
     * accepting that every reboot then gets a free burst. */
    mesh_airtime_init(&s_airtime, (uint32_t)(esp_timer_get_time() / 1000));
    mesh_radio_use(mesh_radio_sx1278());

    BaseType_t radio_created = xTaskCreate(
        radio_task,
        "meshrooom_radio",
        RADIO_TASK_STACK,
        NULL,
        6,
        NULL
    );

    if (radio_created != pdPASS) {
        printf("[FATAL] Could not create radio task.\n");
        return;
    }
    xSemaphoreTake(s_radio_init_done, portMAX_DELAY);
    if (s_radio_init_result != ESP_OK) return;

    /* The web UI shows the settings the radio actually applied. */
    mesh_radio_settings_t radio_config;
    if (mesh_radio_settings(&radio_config)) mesh_web_radio_config(&radio_config);

    BaseType_t cli_created = xTaskCreate(
        serial_cli_task,
        "meshrooom_cli",
        4096,
        NULL,
        5,
        NULL
    );

    if (cli_created != pdPASS) {
        printf("[FATAL] Could not create application tasks.\n");
    }

}
