#include "app_state.h"

#include <stdio.h>
#include <string.h>

#include "esp_random.h"
#include "esp_timer.h"

#include "persistence/counter_store.h"

QueueHandle_t s_command_queue;
QueueHandle_t s_data_queue;
QueueHandle_t s_ack_queue;
QueueHandle_t s_tx_control_queue;
QueueHandle_t s_relay_queue;
SemaphoreHandle_t s_manager_mutex;
SemaphoreHandle_t s_neighbour_mutex;
SemaphoreHandle_t s_route_mutex;

char s_node_id[NODE_ID_MAX_LENGTH + 1] = "NODE_UNSET";
char s_display_name[MESH_MAX_NAME_BYTES + 1] = "Mesh Node";
/* CLI submits and radio reports results through the manager under s_manager_mutex. */
mesh_manager_t s_message_manager;
/* Frame acceptance is owned by radio_task; see mesh_node.h. */
mesh_node_t s_node;
mesh_crypto_key_t s_key;
uint32_t s_nonce_prefix;
/* Account announcements, written by radio_task and read by the web layer;
 * both take s_neighbour_mutex. */
mesh_neighbour_table_t s_neighbours;
mesh_identity_table_t s_identity;
/* Link-state records heard from peers, written by radio_task and read by the
 * web layer; both take s_route_mutex. */
mesh_route_table_t s_route_table;
mesh_hold_t s_hold;
mesh_airtime_t s_airtime;
uint16_t s_self_node;
unsigned s_waiting_retry;
uint32_t s_relay_drops;
uint32_t s_tx_control_overflows;
uint32_t s_tx_data_overflows;
uint32_t s_ack_queue_overflows;
uint32_t s_ack_tx_failures;
uint32_t s_identity_clashes;
char s_last_rx_msg[64] = "-";
char s_last_tx_msg[64] = "-";
int s_last_rssi = 0;

esp_err_t app_state_init(void)
{
    counter_store_init();
    tx_pool_init();

    s_command_queue = xQueueCreate(8, sizeof(serial_command_t));
    s_data_queue = xQueueCreate(TX_DATA_QUEUE_DEPTH, sizeof(tx_handle_t));
    s_ack_queue = xQueueCreate(ACK_QUEUE_DEPTH, sizeof(tx_handle_t));
    s_relay_queue = xQueueCreate(RELAY_QUEUE_DEPTH, sizeof(tx_handle_t));
    s_tx_control_queue = xQueueCreate(TX_CONTROL_QUEUE_DEPTH, sizeof(tx_handle_t));
    s_manager_mutex = xSemaphoreCreateMutex();
    s_neighbour_mutex = xSemaphoreCreateMutex();
    s_route_mutex = xSemaphoreCreateMutex();
    mesh_manager_init(&s_message_manager, esp_random());
    mesh_neighbour_init(&s_neighbours);
    mesh_identity_init(&s_identity);
    mesh_route_table_init(&s_route_table);
    mesh_hold_init(&s_hold);
    /* shortcut: a fresh boot starts with no airtime credit, so the first message
     * can wait ~16 s; upgrade to a pre-filled bucket if boot-time sends matter,
     * accepting that every reboot then gets a free burst. */
    mesh_airtime_init(&s_airtime, (uint32_t)(esp_timer_get_time() / 1000));

    if (!s_command_queue || !s_data_queue || !s_ack_queue || !s_relay_queue ||
        !s_tx_control_queue || !s_manager_mutex || !s_neighbour_mutex || !s_route_mutex)
        return ESP_ERR_NO_MEM;
    return ESP_OK;
}

void copy_node_id(char id[MESH_NODE_ID_LEN + 1])
{
    xSemaphoreTake(s_manager_mutex, portMAX_DELAY);
    snprintf(id, MESH_NODE_ID_LEN + 1, "%s", s_node_id);
    xSemaphoreGive(s_manager_mutex);
}

uint16_t node_number(const char *id)
{
    unsigned value = 0;
    for (const char *p = id; p && *p >= '0' && *p <= '9'; ++p) value = value * 10U + (unsigned)(*p - '0');
    return (uint16_t)value;
}

void node_string(uint16_t node, char out[6])
{
    snprintf(out, 6, "%u", (unsigned)node);
}

/* Live rows for the web task, which cannot touch the radio task's table. */
size_t neighbours_for_web(mesh_web_neighbour_t *out, size_t capacity)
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

/* Verified accounts heard from peers, for the recipient picker. */
size_t accounts_for_web(mesh_web_account_t *out, size_t capacity)
{
    if (!out || !s_neighbour_mutex) return 0;
    mesh_identity_account_t rows[MESH_IDENTITY_LIMIT];
    size_t count = 0;
    xSemaphoreTake(s_neighbour_mutex, portMAX_DELAY);
    count = mesh_identity_accounts(&s_identity, (uint32_t)(esp_timer_get_time() / 1000),
                                   rows, MESH_IDENTITY_LIMIT);
    xSemaphoreGive(s_neighbour_mutex);
    if (count > capacity) count = capacity;
    for (size_t i = 0; i < count; ++i) {
        out[i].node = rows[i].node;
        snprintf(out[i].user, sizeof out[i].user, "%s", rows[i].user);
        out[i].display[0] = 0;
    }
    return count;
}

/* Live link-state rows for the web task, which cannot touch the radio task's
 * table. Expiry already ran in radio_task; this only filters. */
size_t route_for_web(mesh_route_entry_t *out, size_t capacity)
{
    if (!out || !s_route_mutex) return 0;
    size_t count = 0;
    xSemaphoreTake(s_route_mutex, portMAX_DELAY);
    for (size_t i = 0; i < MESH_ROUTE_TABLE_SIZE && count < capacity; ++i)
        if (s_route_table.entries[i].used) out[count++] = s_route_table.entries[i];
    xSemaphoreGive(s_route_mutex);
    return count;
}
