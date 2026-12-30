#ifndef APP_STATE_H
#define APP_STATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

#include "mesh_airtime.h"
#include "mesh_crypto.h"
#include "mesh_filter.h"
#include "mesh_hold.h"
#include "mesh_identity.h"
#include "mesh_mailbox.h"
#include "mesh_manager.h"
#include "mesh_neighbour.h"
#include "mesh_node.h"
#include "mesh_outbox.h"
#include "mesh_protocol.h"
#include "mesh_route.h"
#include "mesh_web.h"
#include "messaging/tx_pool.h"

#define NODE_ID_MAX_LENGTH  MESH_NODE_ID_LEN
#define ACK_QUEUE_DEPTH 8
#define RELAY_QUEUE_DEPTH 8
#define TX_CONTROL_QUEUE_DEPTH 8
#define TX_DATA_QUEUE_DEPTH 24
/* Records refresh well inside MESH_ROUTE_RECORD_TTL_MS (5 min) so a missed
 * broadcast does not drop a peer from every route table. */
#define MESH_ROUTE_BROADCAST_MS 120000u
#define RADIO_TASK_STACK 4096

typedef enum {
    CMD_STATUS,
    CMD_NEIGHBOURS
} command_type_t;

typedef struct {
    command_type_t type;
} serial_command_t;

/* Queues carry only a pool handle: the frame itself lives in tx_pool. */

/* State that more than one task module touches. Each queue and table has one
 * owning task; a foreign reader takes the mutex named beside it. */
extern QueueHandle_t s_command_queue;    /* CLI -> radio_task */
extern QueueHandle_t s_data_queue;       /* senders -> radio_task, tx_handle_t */
extern QueueHandle_t s_ack_queue;
extern QueueHandle_t s_tx_control_queue;
extern QueueHandle_t s_relay_queue;
extern SemaphoreHandle_t s_manager_mutex;   /* s_message_manager */
extern SemaphoreHandle_t s_neighbour_mutex; /* s_neighbours, s_identity */
extern SemaphoreHandle_t s_route_mutex;     /* s_route_table */
extern char s_node_id[NODE_ID_MAX_LENGTH + 1];
extern char s_display_name[MESH_MAX_NAME_BYTES + 1];
extern mesh_manager_t s_message_manager;
extern mesh_node_t s_node;
extern mesh_crypto_key_t s_key;
extern uint32_t s_nonce_prefix;
extern mesh_neighbour_table_t s_neighbours;
extern mesh_identity_table_t s_identity;
extern mesh_route_table_t s_route_table;
extern mesh_hold_t s_hold;
extern mesh_airtime_t s_airtime;
extern uint16_t s_self_node;
extern unsigned s_waiting_retry;
extern uint32_t s_relay_drops;
extern uint32_t s_tx_control_overflows;
extern uint32_t s_tx_data_overflows;
extern uint32_t s_ack_queue_overflows;
extern uint32_t s_ack_tx_failures;
extern uint32_t s_identity_clashes;
extern char s_last_rx_msg[64];
extern char s_last_tx_msg[64];
extern int s_last_rssi;

/* Creates every queue, mutex and table the tasks share. */
esp_err_t app_state_init(void);

/* Small conversions shared by the console, the protocol and the web layer. */
uint16_t node_number(const char *id);
void node_string(uint16_t node, char out[6]);
void copy_node_id(char id[MESH_NODE_ID_LEN + 1]);

/* Live rows for the web task, which cannot touch the radio task's tables. */
size_t neighbours_for_web(mesh_web_neighbour_t *out, size_t capacity);
size_t route_for_web(mesh_route_entry_t *out, size_t capacity);
size_t accounts_for_web(mesh_web_account_t *out, size_t capacity);

#endif
