#include <stdio.h>

#include "app_state.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "mesh_memory.h"
#include "mesh_radio.h"
#include "mesh_storage.h"
#include "mesh_display.h"
#include "mesh_web.h"
#include "messaging/message_receive.h"
#include "messaging/message_send.h"
#include "persistence/counter_store.h"
#include "persistence/keys.h"
#include "persistence/mailbox_store.h"
#include "persistence/outbox_store.h"
#include "protocol/protocol_handlers.h"
#include "tasks/radio_task.h"
#include "tasks/reset_button_task.h"
#include "tasks/serial_cli_task.h"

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

static const char *TAG = "app_main";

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

    if (app_state_init() != ESP_OK) {
        printf("[FATAL] Could not create message queues or manager mutex.\n");
        return;
    }
    mailbox_store_init();

    mesh_boot_state_t boot_state;
    esp_err_t web_result=mesh_web_start(&boot_state,s_node_id,s_display_name);
    if(web_result!=ESP_OK){printf("[FATAL] Web and identity startup failed: %s\n",esp_err_to_name(web_result));return;}
    reset_button_task_start();
    esp_err_t storage_result=mesh_storage_init(mesh_web_boot_id());
    if(storage_result!=ESP_OK)printf("[WARN] Persistent storage unavailable: %s; LoRa messaging remains enabled.\n",esp_err_to_name(storage_result));
    if(boot_state!=MESH_BOOT_CONFIGURED){
        printf("[SETUP] Radio disabled. AP: MeshRoom at 192.168.4.1. Join and configure this node.\n");
        mesh_display_init();
        mesh_display_set_setup_mode(true);
        return;
    }

    s_self_node=node_number(s_node_id);
    if (!keys_load()) {
        /* A shared build-time key would put every frame on the air in a form
         * any copy of this firmware can read, so no key means no radio. */
        printf("[SETUP] Radio disabled: no stored key. AP: MeshRoom at 192.168.4.1.\n");
        printf("[SETUP] Set one on the console: key set <64 hex>\n");
        mesh_display_init();
        mesh_display_status("NO KEY", "KEY SET <64 HEX>", "ON THE CONSOLE", "RADIO OFF");
        cli_task_start();
        return;
    }
    esp_err_t counter_result = counter_store_load(&s_nonce_prefix);
    if (counter_result != ESP_OK) {
        printf("[SETUP] Radio disabled: counter store failed: %s.\n", esp_err_to_name(counter_result));
        mesh_display_init();
        mesh_display_status("COUNTERS", "UNAVAILABLE", esp_err_to_name(counter_result), "RADIO OFF");
        cli_task_start();
        return;
    }
    printf("[CRYPTO] Nonce prefix %08x (stored)\n", (unsigned)s_nonce_prefix);
    identity_key_load();
    outbox_load();
    mailbox_load();
    if (!receive_init()) { printf("[FATAL] Could not allocate the duplicate cache.\n"); return; }

    /* Optional debug/status display. No-op when MESH_DEBUG_DISPLAY is 0.
     * Refreshes itself on a timer; no one-shot status here. */
    mesh_display_init();
    mesh_web_set_sender(mesh_send);
    announce_identity();
    queue_route_request();
    outbox_query_pending();
    mesh_web_set_neighbours_source(neighbours_for_web);
    mesh_web_set_route_source(route_for_web);
    mesh_web_set_receipt_source(mailbox_receipt);
    mesh_web_set_accounts_source(accounts_for_web);
    mesh_web_set_airtime_source(web_airtime_wait);
    mesh_radio_use(mesh_radio_sx1278());

    // Validate node ID uniqueness after boot:
    // Neighbors may have been heard by radio task; check once here.
    {
        uint16_t my_id = node_number(s_node_id);
        xSemaphoreTake(s_neighbour_mutex, portMAX_DELAY);
        int16_t conflict_rssi = 0;
        uint32_t conflict_age_s = 0;
        for (size_t i = 0; i < MESH_NEIGHBOUR_LIMIT; i++) {
            if (s_neighbours.entries[i].used && s_neighbours.entries[i].node != 0) {
                if (s_neighbours.entries[i].node == my_id) {
                    conflict_rssi = s_neighbours.entries[i].rssi_dbm;
                    uint32_t now_ms = esp_timer_get_time() / 1000;
                    uint32_t heard_age_s = now_ms - s_neighbours.entries[i].last_heard_ms / 1000;
                    conflict_age_s = heard_age_s > 0 ? heard_age_s : 1;
                    ESP_LOGW(TAG, "Node ID %s conflicts with neighbor node %u (RSSI %ddBm, heard %.1fs ago); keeping original ID",
                             s_node_id, s_neighbours.entries[i].node, conflict_rssi, conflict_age_s);
                    break;
                }
            }
        }
        xSemaphoreGive(s_neighbour_mutex);
    }

    /* Keep the serial console available without a radio so storage and
     * identity commands can still be used on a bare board. */
    if (!radio_task_start()) { cli_task_start(); return; }
    cli_task_start();
}
