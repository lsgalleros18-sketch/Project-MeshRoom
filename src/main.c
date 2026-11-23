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
#define DATA_QUEUE_DEPTH 4
#define ACK_QUEUE_DEPTH 4
#define RELAY_QUEUE_DEPTH 4
#define SERIAL_LINE_LENGTH  256
#define SERIAL_UART_NUM      UART_NUM_0
#define SERIAL_UART_RX_BUFFER_SIZE 2048

typedef enum {
    CMD_STATUS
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
static SemaphoreHandle_t s_manager_mutex;

static char s_node_id[NODE_ID_MAX_LENGTH + 1] = "NODE_UNSET";
static char s_display_name[MESH_MAX_NAME_BYTES + 1] = "Mesh Node";
/* CLI submits and radio reports results through the manager under s_manager_mutex. */
static mesh_manager_t s_message_manager;
/* Frame acceptance is owned by radio_task; see mesh_node.h. */
static mesh_node_t s_node;
static mesh_dedup_entry_t *s_dedup_entries;
static mesh_crypto_key_t s_key;
static uint32_t s_nonce_prefix;
static mesh_counter_block_t s_seq_block;
static mesh_counter_block_t s_nonce_block;
static SemaphoreHandle_t s_counter_mutex;
static QueueHandle_t s_relay_queue;
static uint16_t s_self_node;
static uint32_t s_relay_drops;
static uint32_t s_ack_queue_overflows;
static uint32_t s_ack_tx_failures;
static uint8_t s_consecutive_acks;
static esp_err_t s_radio_init_result = ESP_FAIL;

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
    bool was_pressed=false;uint64_t pressed_at=0;int last_color=-1;
    for(;;){
        bool pressed=gpio_get_level(GPIO_NUM_0)==0;uint64_t now=(uint64_t)esp_timer_get_time();
        if(pressed&&!was_pressed){pressed_at=now;last_color=-1;was_pressed=true;}
        if(pressed&&was_pressed&&now-pressed_at>=3000000ULL){int color=(int)(((now-pressed_at-3000000ULL)/350000ULL)%3U);if(color!=last_color){last_color=color;if(color==0)onboard_rgb(led,encoder,255,0,0);else if(color==1)onboard_rgb(led,encoder,255,100,0);else onboard_rgb(led,encoder,0,255,0);}}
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
        uint32_t prefix = 0;
        if (nvs_get_u32(h, "nonce_prefix", &prefix) != ESP_OK) {
            prefix = esp_random();
            (void)nvs_set_u32(h, "nonce_prefix", prefix);
        }
        s_nonce_prefix = prefix;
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
    if (!stored) {
        memcpy(s_key.bytes, s_dev_key, sizeof s_dev_key);
        printf("[CRYPTO] No stored key; using the build-time development key.\n");
    }
    printf("[CRYPTO] Nonce prefix %08x\n", (unsigned)s_nonce_prefix);
    char fingerprint[9];
    if (mesh_crypto_key_fingerprint(&s_key, fingerprint)) {
        printf("[CRYPTO] Key fingerprint %s%s\n", fingerprint,
               stored ? "" : " (development key)");
        mesh_web_set_key_fingerprint(fingerprint);
    }
}

static bool mesh_send(const char *destination, const uint8_t *payload, size_t length, uint32_t local_handle, uint32_t *sent_id, mesh_web_send_error_t *error)
{
    bool broadcast = mesh_node_id_is_broadcast(destination);
    if(error)*error=MESH_WEB_SEND_INTERNAL;
    char active_name[MESH_MAX_NAME_BYTES + 1]; mesh_web_copy_name(active_name);
    uint8_t encoded[MESH_V3_MAX_PAYLOAD]; size_t encoded_length = 0;
    if ((!broadcast && !mesh_node_id_numeric_valid(destination)) || !payload || length == 0 ||
        !mesh_v3_payload_encode(active_name, (const char *)payload, encoded, sizeof(encoded), &encoded_length)) return false;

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
    if(!ok&&error&&serialized&&status_bound)*error=MESH_WEB_SEND_QUEUE_FULL;
    if (reserved_slot >= 0) {
        if (ok) mesh_manager_commit(&s_message_manager, (size_t)reserved_slot);
        else mesh_manager_release(&s_message_manager, (size_t)reserved_slot);
    }
    xSemaphoreGive(s_manager_mutex);
    if (ok && sent_id) *sent_id = (uint32_t)seq;
    if(ok&&error)*error=MESH_WEB_SEND_NONE;
    if (ok) printf("[TX] Queued DATA to %s, seq %u\n", destination, (unsigned)(uint32_t)seq);
    else printf("[TX] Send rejected: DATA queue full or packet invalid\n");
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

    if (result.deliver) {
        if (frame.type == MESH_TYPE_ACK) {
            uint16_t origin_node = 0; uint64_t origin_seq = 0;
            if (mesh_v3_ack_decode(frame.payload, frame.payload_length, &origin_node, &origin_seq) &&
                origin_node == s_self_node)
                mesh_on_ack((uint32_t)origin_seq, frame.origin_node);
        } else {
            mesh_data_view_t message;
            if (mesh_v3_payload_decode(frame.payload, frame.payload_length, &message)) {
                char source[6], destination[6];
                char name[MESH_V3_MAX_NAME_BYTES + 1], text[MESH_V3_MAX_TEXT_BYTES + 1];
                node_string(frame.origin_node, source);
                if (frame.destination_node) node_string(frame.destination_node, destination);
                else snprintf(destination, sizeof(destination), "%s", MESH_BROADCAST_ID);
                memcpy(name, message.name, message.name_length); name[message.name_length] = 0;
                memcpy(text, message.text, message.text_length); text[message.text_length] = 0;
                mesh_web_incoming(source, destination, name, text);
                if (((++accepted_count) & 63U) == 1U)
                    printf("[RX] %u messages accepted; last from %u, RSSI %d dBm\n",
                           (unsigned)accepted_count, (unsigned)frame.origin_node, rssi_dbm);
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

static void process_serial_line(char *line)
{
    char verb[16] = {0};
    char argument[NODE_ID_MAX_LENGTH + 1] = {0};
    char text[SERIAL_LINE_LENGTH] = {0};

    int fields = sscanf(
        line,
        "%15s %15s %255[^\r\n]",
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
        bool valid_destination =
            (strcmp(argument, "*") == 0) || valid_node_id(argument);

        if (fields < 3 || !valid_destination || text[0] == '\0') {
            printf("[ERROR] Use: send 2345 Your message\n");
            printf("[ERROR] Or:  send * Broadcast message\n");
            return;
        }

        size_t max_bytes=mesh_web_max_message_bytes();
        if (strlen(text) > max_bytes) {
            printf("[TX] Send rejected: message exceeds %u UTF-8 bytes for this Display Name.\n", (unsigned)max_bytes);
            return;
        }

        char display_name[MESH_MAX_NAME_BYTES+1];mesh_web_copy_name(display_name);
        uint32_t handle=mesh_web_reserve_outbound(argument,text,display_name);
        if(handle==0||handle==UINT32_MAX||handle==UINT32_MAX-1){printf("[TX] Send rejected: local history or status capacity is full.\n");return;}
        if (!mesh_send(argument, (const uint8_t *)text, strlen(text), handle, NULL, NULL)){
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

    xSemaphoreTake(s_manager_mutex, portMAX_DELAY);
    count = mesh_manager_expire(&s_message_manager, now_ms, expired, MESH_PENDING_CAPACITY);

    for (size_t i = 0; i < count; ++i) {
        if (!expired[i].retry) {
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

    /* Reported after the manager mutex: the web layer takes its own locks. */
    for (size_t i = 0; i < failed_count; ++i) mesh_web_tx_result(failed_handles[i], false, false);
}

/* ============================================================
 * RADIO TASK
 *
 * This task owns the radio after initialization.
 * It initializes and operates the radio, and owns RX duplicate history.
 * ============================================================ */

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

    while (1) {
        if (xQueueReceive(s_command_queue, &command, 0) == pdTRUE) {

            switch (command.type) {

                case CMD_STATUS:
                    copy_node_id(local_id);
                    printf("\n[STATUS]\n");
                    printf("  Node ID:  %s\n", local_id);
                    printf("  Radio:    SX127x version 0x%02X\n",
                           mesh_radio()->version());
                    printf("  Frequency: 433 MHz\n");
                    printf("  LoRa:     SF7 / BW125 / CR4/5\n");
                    printf("  RX mode:  continuous\n\n");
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

        tx_item_t relay_item;
        if (xQueuePeek(s_relay_queue, &relay_item, 0) == pdTRUE &&
            relay_item.due_ms <= (uint64_t)(esp_timer_get_time() / 1000) &&
            xQueueReceive(s_relay_queue, &relay_item, 0) == pdTRUE) {
            if (!mesh_radio()->send(relay_item.bytes, relay_item.length)) ++s_relay_drops;
        }

        tx_item_t item;
        bool have_data = xQueuePeek(s_data_queue, &item, 0) == pdTRUE;
        bool have_ack = xQueuePeek(s_ack_queue, &item, 0) == pdTRUE;
        QueueHandle_t selected = NULL;
        /* Count completed ACK attempts, not dequeues; three ACKs bound priority. */
        mesh_tx_kind_t tx_kind = mesh_tx_select(have_data, have_ack, s_consecutive_acks);
        if (tx_kind == MESH_TX_ACK) selected = s_ack_queue;
        else if (tx_kind == MESH_TX_DATA) selected = s_data_queue;
        if (selected && xQueueReceive(selected, &item, 0) == pdTRUE) {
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

    s_data_queue = xQueueCreate(DATA_QUEUE_DEPTH, sizeof(tx_item_t));
    s_ack_queue = xQueueCreate(ACK_QUEUE_DEPTH, sizeof(tx_item_t));
    s_relay_queue = xQueueCreate(RELAY_QUEUE_DEPTH, sizeof(tx_item_t));
    s_counter_mutex = xSemaphoreCreateMutex();
    s_radio_init_done = xSemaphoreCreateBinary();
    s_manager_mutex = xSemaphoreCreateMutex();
    mesh_manager_init(&s_message_manager, esp_random());
    if (!s_data_queue || !s_ack_queue || !s_relay_queue || !s_radio_init_done ||
        !s_manager_mutex || !s_counter_mutex) {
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
    size_t dedup_capacity=MESH_DEDUP_LIMIT;
    s_dedup_entries=heap_caps_malloc(dedup_capacity*sizeof(mesh_dedup_entry_t),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!s_dedup_entries){dedup_capacity=1024;s_dedup_entries=heap_caps_malloc(dedup_capacity*sizeof(mesh_dedup_entry_t),MALLOC_CAP_8BIT);}
    if(!s_dedup_entries){printf("[FATAL] Could not allocate the duplicate cache.\n");return;}
    mesh_node_init(&s_node,s_self_node,&s_key,s_dedup_entries,dedup_capacity);
    printf("[READY] Node %u, duplicate cache %u entries\n",(unsigned)s_self_node,(unsigned)dedup_capacity);
    esp_err_t storage_result=mesh_storage_init(mesh_web_boot_id());
    if(storage_result!=ESP_OK)printf("[WARN] Persistent storage unavailable: %s; LoRa messaging remains enabled.\n",esp_err_to_name(storage_result));
    mesh_web_set_sender(mesh_send);
    mesh_radio_use(mesh_radio_sx1278());

    BaseType_t radio_created = xTaskCreate(
        radio_task,
        "meshrooom_radio",
        4096,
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
