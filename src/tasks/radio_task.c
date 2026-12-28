#include "tasks/radio_task.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_state.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mesh_radio.h"
#include "mesh_schedule.h"
#include "mesh_web.h"
#include "messaging/ack.h"
#include "nvs.h"
#include "messaging/message_receive.h"
#include "messaging/retry.h"
#include "persistence/mailbox_store.h"
#include "persistence/outbox_store.h"
#include "protocol/protocol_handlers.h"
#include "protocol/relay.h"

static uint8_t s_consecutive_acks;
/* Passes a relay was ready but a higher class was chosen; see mesh_schedule.h. */
static uint8_t s_background_age;
static SemaphoreHandle_t s_radio_init_done;
static esp_err_t s_radio_init_result = ESP_FAIL;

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

uint32_t web_airtime_wait(uint32_t airtime_ms)
{
    return mesh_airtime_wait_ms(&s_airtime, MESH_AIRTIME_USER, airtime_ms,
                                (uint32_t)(esp_timer_get_time() / 1000));
}

/* High-water is a minimum, so one line a minute is enough to see the low point
 * with or without a burst. */
static void radio_stack_report(void)
{
    static uint32_t last_ms;
    uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    if (now_ms - last_ms < 60000) return;
    last_ms = now_ms;
    printf("[STACK] radio high-water %u B free of %u\n",
           (unsigned)uxTaskGetStackHighWaterMark(NULL), (unsigned)RADIO_TASK_STACK);
}

static void print_status(const char *local_id)
{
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
}

static void print_neighbours(void)
{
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
}

static void handle_command(void)
{
    serial_command_t command;
    char local_id[MESH_NODE_ID_LEN + 1];
    if (xQueueReceive(s_command_queue, &command, 0) != pdTRUE) return;
    switch (command.type) {
        case CMD_STATUS:
            copy_node_id(local_id);
            print_status(local_id);
            break;
        case CMD_NEIGHBOURS:
            print_neighbours();
            break;
        default:
            printf("[ERROR] Unknown internal command.\n");
            break;
    }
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
    /* The boot identity announce runs before the radio task starts, so the
     * first route record can follow shortly after it instead of waiting a
     * full refresh interval. */
    uint32_t route_due_ms = (uint32_t)(esp_timer_get_time() / 1000) + 15000u;

    while (1) {
        uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);

        handle_command();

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
        mesh_neighbour_tick(&s_neighbours, now_ms);
        /* A neighbour that just went down can no longer carry a frame: drop
         * its link-state entry and invalidate cached routes so the next hop
         * is recomputed instead of waiting for the 5-minute TTL. */
        uint16_t down[MESH_NEIGHBOUR_LIMIT];
        size_t down_count = 0;
        for (size_t i = 0; i < MESH_NEIGHBOUR_LIMIT; ++i) {
            const mesh_neighbour_t *nb = &s_neighbours.entries[i];
            if (nb->used && nb->missed >= MESH_NEIGHBOUR_MISSED_DOWN &&
                nb->node != s_self_node && down_count < MESH_NEIGHBOUR_LIMIT)
                down[down_count++] = nb->node;
        }
        xSemaphoreGive(s_neighbour_mutex);
        if (down_count) {
            xSemaphoreTake(s_route_mutex, portMAX_DELAY);
            for (size_t i = 0; i < down_count; ++i)
                (void)mesh_route_table_remove(&s_route_table, down[i]);
            xSemaphoreGive(s_route_mutex);
        }

        /* Persist the replay window periodically so a reboot keeps the last 64
         * counters per transmitter (hardening; counter blocks already prevent
         * nonce reuse). */
        static uint32_t s_replay_save_ms;
        if ((int32_t)(now_ms - s_replay_save_ms) >= 60000) {
            s_replay_save_ms = now_ms;
            size_t sz = 4 + 1 + MESH_NODE_LIMIT * (2 + 8 + 8);
            if (sz) {
                uint8_t *buf = malloc(sz);
                if (buf && mesh_replay_table_store(&s_node.replay, buf, sz) == sz) {
                    nvs_handle_t h;
                    if (nvs_open("meshroom", NVS_READWRITE, &h) == ESP_OK) {
                        (void)nvs_set_blob(h, "replay_tbl", buf, sz);
                        (void)nvs_commit(h);
                        nvs_close(h);
                    }
                }
                free(buf);
            }
        }

        if ((int32_t)(now_ms - hello_due_ms) >= 0) {
            queue_hello();
            announce_identity();
            hello_due_ms = now_ms + mesh_hello_delay_ms(esp_random());
        }
        if ((int32_t)(now_ms - route_due_ms) >= 0) {
            queue_route_record();
            xSemaphoreTake(s_route_mutex, portMAX_DELAY);
            mesh_route_table_expire(&s_route_table, now_ms, MESH_ROUTE_RECORD_TTL_MS);
            xSemaphoreGive(s_route_mutex);
            route_due_ms = now_ms + MESH_ROUTE_BROADCAST_MS;
        }

        /* Class order comes from mesh_schedule, so this task and main.c cannot
         * drift back to a relay-first or ACK-last loop. Control frames own no
         * manager slot, so a send neither completes nor fails a message. */
        tx_handle_t relay_handle = 0, control_handle = 0, chat_handle = 0, ack_handle = 0;
        tx_frame_t *relay_item = NULL, *control_item = NULL, *chat_item = NULL, *ack_item = NULL;
        bool relay_ready = xQueuePeek(s_relay_queue, &relay_handle, 0) == pdTRUE &&
                           (relay_item = tx_pool_get(relay_handle)) != NULL &&
                           relay_item->due_ms <= (uint64_t)now_ms &&
                           airtime_ready(MESH_AIRTIME_CONTROL, relay_item->length);
        bool control_ready = xQueuePeek(s_tx_control_queue, &control_handle, 0) == pdTRUE &&
                             (control_item = tx_pool_get(control_handle)) != NULL &&
                             airtime_ready(MESH_AIRTIME_CONTROL, control_item->length);
        bool chat_ready = xQueuePeek(s_data_queue, &chat_handle, 0) == pdTRUE &&
                          (chat_item = tx_pool_get(chat_handle)) != NULL &&
                          airtime_ready(MESH_AIRTIME_USER, chat_item->length);
        bool ack_ready = xQueuePeek(s_ack_queue, &ack_handle, 0) == pdTRUE &&
                         (ack_item = tx_pool_get(ack_handle)) != NULL &&
                         airtime_ready(MESH_AIRTIME_ACK, ack_item->length);
        mesh_sched_input_t sched = {
            .ack_ready = ack_ready, .control_ready = control_ready,
            .chat_ready = chat_ready, .background_ready = relay_ready,
            .completed_acks = s_consecutive_acks, .background_age = s_background_age,
        };
        mesh_sched_result_t pick = mesh_sched_next(&sched);
        s_background_age = (uint8_t)pick.background_age;
        QueueHandle_t selected = NULL;
        tx_handle_t handle = 0;
        tx_frame_t *item = NULL;
        mesh_airtime_class_t cost = MESH_AIRTIME_CONTROL;
        switch (pick.chosen) {
            case MESH_SCHED_ACK: selected = s_ack_queue; handle = ack_handle; item = ack_item; cost = MESH_AIRTIME_ACK; break;
            case MESH_SCHED_CONTROL: selected = s_tx_control_queue; handle = control_handle; item = control_item; break;
            case MESH_SCHED_CHAT: selected = s_data_queue; handle = chat_handle; item = chat_item; cost = MESH_AIRTIME_USER; break;
            case MESH_SCHED_BACKGROUND: selected = s_relay_queue; handle = relay_handle; item = relay_item; break;
            default: break;
        }
        if (selected && item && item->cancelled) {
            /* A relay copy that another node already carried: drop it. */
            if (xQueueReceive(selected, &handle, 0) == pdTRUE) tx_pool_free(handle);
            selected = NULL;
            item = NULL;
        }
        if (selected && item && airtime_fits(cost, item->length) &&
            xQueueReceive(selected, &handle, 0) == pdTRUE) {
            bool success = mesh_radio()->send(item->bytes, item->length);
            if (pick.chosen == MESH_SCHED_ACK) {
                s_consecutive_acks = mesh_tx_attempt_completed(MESH_TX_ACK, s_consecutive_acks);
                if (success) printf("[TX] ACK transmission completed\n");
                else { ++s_ack_tx_failures; printf("[TX] ACK transmission failed (%u total)\n", (unsigned)s_ack_tx_failures); }
            } else if (pick.chosen == MESH_SCHED_CHAT) {
                s_consecutive_acks = mesh_tx_attempt_completed(MESH_TX_DATA, s_consecutive_acks);
                if (success) { mesh_on_tx_done(item->message_id); if(item->local_handle)mesh_web_tx_result(item->local_handle,true,item->awaiting_ack); printf("[TX] Radio transmission completed\n"); }
                else { mesh_on_tx_failed(item->message_id); if(item->local_handle)mesh_web_tx_result(item->local_handle,false,item->awaiting_ack); printf("[TX] DATA transmission failed\n"); }
            } else if (pick.chosen == MESH_SCHED_CONTROL) {
                s_consecutive_acks = 0;
                const char *control_name = item->type == MESH_TYPE_ROUTE ? "route record" : "HELLO beacon";
                if (success) printf("[TX] %s sent\n", control_name);
                else { ++s_tx_control_overflows; printf("[TX] %s failed (%u total)\n", control_name, (unsigned)s_tx_control_overflows); }
            } else {
                s_consecutive_acks = 0;
                if (!success) ++s_relay_drops;
            }
            tx_pool_free(handle);
        }
        vTaskDelay(1);
    }
}

bool radio_task_ready(void)
{
    return s_radio_init_result == ESP_OK;
}

bool radio_task_start(void)
{
    s_radio_init_done = xSemaphoreCreateBinary();
    if (!s_radio_init_done ||
        xTaskCreate(radio_task, "meshrooom_radio", RADIO_TASK_STACK, NULL, 6, NULL) != pdPASS) {
        printf("[FATAL] Could not create radio task.\n");
        return false;
    }
    xSemaphoreTake(s_radio_init_done, portMAX_DELAY);
    if (s_radio_init_result != ESP_OK) return false;
    /* The web UI shows the settings the radio actually applied. */
    mesh_radio_settings_t radio_config;
    if (mesh_radio_settings(&radio_config)) mesh_web_radio_config(&radio_config);
    return true;
}
