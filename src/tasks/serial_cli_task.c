#include "tasks/serial_cli_task.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "app_state.h"
#include "driver/uart.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mesh_crypto.h"
#include "mesh_memory.h"
#include "mesh_radio.h"
#include "nvs.h"
#include "mesh_storage.h"
#include "mesh_web.h"
#include "messaging/message_send.h"
#include "persistence/keys.h"

#define SERIAL_LINE_LENGTH  256
#define SERIAL_UART_NUM      UART_NUM_0
#define SERIAL_UART_RX_BUFFER_SIZE 2048

esp_err_t serial_uart_init(void)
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

static void print_help(void)
{
    printf("\nMeshRoom Serial Commands\n");
    printf("-------------------------\n");
    printf("help                         Show this help\n");
    printf("id 1234                      (Configured identity is read-only)\n");
    printf("status                       Show radio/node status\n");
    printf("storage clear-gap            Clear handled persistence-gap marker\n");
    printf("history backup               Copy sealed history to the SD card\n");
    printf("history restore              Import sealed history from the SD card\n");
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
        char fingerprint[9];
        identity_fingerprint(fingerprint);
        printf("[IDENTITY] Signing key %s (%s).\n", fingerprint,
               identity_ready() ? "ECDSA P-256, generated on this node" : "unsigned records only");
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

    if (strcasecmp(verb, "history") == 0) {
        uint32_t records = 0;
        if (fields == 2 && strcasecmp(argument, "backup") == 0) {
            if (mesh_storage_backup(&records, 30000) == ESP_OK)
                printf("[HISTORY] %u encrypted records copied to the SD card.\n", (unsigned)records);
            else
                printf("[HISTORY] Backup failed; a mounted card and a healthy history store are required.\n");
        } else if (fields == 2 && strcasecmp(argument, "restore") == 0) {
            if (mesh_storage_restore(&records, 30000) == ESP_OK)
                printf("[HISTORY] %u encrypted records restored.\n", (unsigned)records);
            else
                printf("[HISTORY] Restore failed; a mounted card and a healthy history store are required.\n");
        } else {
            printf("[HISTORY] Use: history backup | history restore.\n");
        }
        return;
    }

    if (strcasecmp(verb, "id") == 0) {
        if (fields < 2 || !mesh_node_id_numeric_valid(argument)) {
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
            ((strcmp(destination, "*") == 0) || mesh_node_id_numeric_valid(destination));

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

void cli_task_start(void)
{
    if (xTaskCreate(serial_cli_task, "meshrooom_cli", 4096, NULL, 5, NULL) != pdPASS)
        printf("[FATAL] Could not create application tasks.\n");
}
