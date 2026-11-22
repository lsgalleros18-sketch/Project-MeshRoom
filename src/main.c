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

#include "driver/gpio.h"
#include "driver/rmt_tx.h"
#include "driver/rmt_encoder.h"
#include "driver/spi_master.h"
#include "driver/uart.h"
#include "esp_err.h"
#include "esp_random.h"
#include "esp_timer.h"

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

/* ---------- Hardware pins: ESP32-S3 ---------- */

#define LORA_SCK_GPIO       GPIO_NUM_12
#define LORA_MISO_GPIO      GPIO_NUM_13
#define LORA_MOSI_GPIO      GPIO_NUM_11
#define LORA_NSS_GPIO       GPIO_NUM_10
#define LORA_RST_GPIO       GPIO_NUM_9

/* DIO0 is connected to GPIO4, but not used by this polling test. */
#define LORA_DIO0_GPIO      GPIO_NUM_4

/* ---------- Radio configuration ---------- */

#define LORA_FREQUENCY_HZ   433000000UL
#define LORA_MAX_PAYLOAD    255
#define LORA_SPI_CLOCK_HZ   1000000
#define LORA_TX_TIMEOUT_MARGIN_MS  1000
#define LORA_TX_POLL_INTERVAL_MS   5

_Static_assert(MESH_MAX_PACKET_SIZE <= LORA_MAX_PAYLOAD, "protocol packet exceeds the SX127x FIFO helper limit");

/* SX1278 operating modes */
#define MODE_SLEEP          0x00
#define MODE_STANDBY        0x01
#define MODE_TX             0x03
#define MODE_RX_CONTINUOUS  0x05

#define OP_MODE_LONG_RANGE  0x80
#define OP_MODE_LOW_FREQ    0x08

/* SX1278 register addresses: LoRa mode */
#define REG_FIFO                    0x00
#define REG_OP_MODE                 0x01
#define REG_FRF_MSB                 0x06
#define REG_FRF_MID                 0x07
#define REG_FRF_LSB                 0x08
#define REG_PA_CONFIG               0x09
#define REG_LNA                     0x0C
#define REG_FIFO_ADDR_PTR           0x0D
#define REG_FIFO_TX_BASE_ADDR       0x0E
#define REG_FIFO_RX_BASE_ADDR       0x0F
#define REG_FIFO_RX_CURRENT_ADDR    0x10
#define REG_IRQ_FLAGS_MASK          0x11
#define REG_IRQ_FLAGS               0x12
#define REG_RX_NB_BYTES             0x13
#define REG_PKT_RSSI_VALUE          0x1A
#define REG_MODEM_CONFIG_1          0x1D
#define REG_MODEM_CONFIG_2          0x1E
#define REG_PREAMBLE_MSB            0x20
#define REG_PREAMBLE_LSB            0x21
#define REG_PAYLOAD_LENGTH          0x22
#define REG_MODEM_CONFIG_3          0x26
#define REG_DETECT_OPTIMIZE         0x31
#define REG_DETECTION_THRESHOLD     0x37
#define REG_SYNC_WORD               0x39
#define REG_VERSION                 0x42

/* IRQ flags */
#define IRQ_TX_DONE                 0x08
#define IRQ_RX_DONE                 0x40
#define IRQ_PAYLOAD_CRC_ERROR       0x20

/* LoRa modem settings used below: SF7, BW 125 kHz, CR 4/5, explicit header. */
#define LORA_BANDWIDTH_HZ           125000U
#define LORA_SPREADING_FACTOR       7U
#define LORA_CODING_RATE_DENOM      5U
#define LORA_PREAMBLE_SYMBOLS       8U

/* ---------- Serial command queue ---------- */

#define NODE_ID_MAX_LENGTH  MESH_NODE_ID_LEN
#define DATA_QUEUE_DEPTH 4
#define ACK_QUEUE_DEPTH 4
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
    uint8_t bytes[MESH_MAX_PACKET_SIZE];
    uint16_t length;
    uint32_t message_id;
    uint32_t local_handle;
    uint8_t type;
    bool awaiting_ack;
} tx_item_t;

/* Queue copies are by value: 4 DATA + 4 ACK items use about 2.1 KiB. */

static spi_device_handle_t s_lora_spi;
static QueueHandle_t s_command_queue;
static QueueHandle_t s_data_queue;
static QueueHandle_t s_ack_queue;
static SemaphoreHandle_t s_radio_init_done;
static SemaphoreHandle_t s_manager_mutex;

static char s_node_id[NODE_ID_MAX_LENGTH + 1] = "NODE_UNSET";
static char s_display_name[MESH_MAX_NAME_BYTES + 1] = "Mesh Node";
static uint8_t s_radio_version = 0;
/* CLI submits and radio reports results through the manager under s_manager_mutex. */
static mesh_manager_t s_message_manager;
/* RX duplicate history is owned and accessed only by radio_task. */
static mesh_duplicate_cache_t s_duplicates;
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

static bool mesh_send(const char *destination, const uint8_t *payload, size_t length, uint32_t local_handle, uint32_t *sent_id, mesh_web_send_error_t *error)
{
    bool broadcast = mesh_node_id_is_broadcast(destination);
    uint8_t encoded_payload[MESH_MAX_PAYLOAD]; size_t encoded_length = 0;
    if(error)*error=MESH_WEB_SEND_INTERNAL;
    char active_name[MESH_MAX_NAME_BYTES + 1]; mesh_web_copy_name(active_name);
    if ((!broadcast && !mesh_node_id_numeric_valid(destination)) || !payload || length == 0 ||
        !mesh_data_payload_encode(active_name, (const char *)payload, encoded_payload, sizeof(encoded_payload), &encoded_length)) return false;

    xSemaphoreTake(s_manager_mutex, portMAX_DELAY);
    if (strcmp(s_node_id, "NODE_UNSET") == 0) { xSemaphoreGive(s_manager_mutex); return false; }
    uint32_t id = 0;
    int reserved_slot = -1;
    if (broadcast) id = mesh_manager_broadcast_id(&s_message_manager);
    else {reserved_slot = mesh_manager_reserve(&s_message_manager, s_node_id, destination, encoded_payload, encoded_length, &id);if(reserved_slot>=0)s_message_manager.pending[reserved_slot].local_handle=local_handle;}
    if (!id || (!broadcast && reserved_slot < 0)) {
        xSemaphoreGive(s_manager_mutex);
        if(error&&reserved_slot==-2)*error=MESH_WEB_SEND_PENDING_FULL;
        printf(reserved_slot == -2 ? "[TX] Send rejected: pending table full\n" : "[TX] Send rejected: message ID allocation failed\n");
        return false;
    }
    mesh_packet_t packet = {.type=MESH_TYPE_DATA, .message_id=id, .payload_length=(uint8_t)encoded_length};
    snprintf(packet.source, sizeof(packet.source), "%s", s_node_id);
    snprintf(packet.destination, sizeof(packet.destination), "%s", destination);
    memcpy(packet.payload, encoded_payload, encoded_length);
    if (broadcast) {
        /* Broadcast IDs are also assigned by the manager, but do not occupy its pending table. */
    }
    tx_item_t item = {.message_id=id, .local_handle=local_handle, .type=MESH_TYPE_DATA, .awaiting_ack=!broadcast}; size_t encoded = 0;
    bool ok = mesh_packet_serialize(&packet, item.bytes, sizeof(item.bytes), &encoded);
    item.length = (uint16_t)encoded;
    bool status_bound=true;
    if (ok && local_handle) {status_bound=mesh_web_bind_outbound(local_handle,id,broadcast);ok=status_bound;}
    bool serialized=ok;
    if (ok) ok = xQueueSend(s_data_queue, &item, 0) == pdTRUE;
    if(!ok&&error&&serialized&&status_bound)*error=MESH_WEB_SEND_QUEUE_FULL;
    if (reserved_slot >= 0) {
        if (ok) mesh_manager_commit(&s_message_manager, (size_t)reserved_slot);
        else mesh_manager_release(&s_message_manager, (size_t)reserved_slot);
    }
    xSemaphoreGive(s_manager_mutex);
    if (ok && sent_id) *sent_id=id;
    if(ok&&error)*error=MESH_WEB_SEND_NONE;
    if (ok) printf("[TX] Queued DATA to %s, message ID %u\n", destination, (unsigned)id);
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

static void duplicate_add(const char *source, uint32_t id)
{
    mesh_duplicate_add(&s_duplicates, source, id);
}

static bool queue_ack(const char *source, const char *local_id, uint32_t id)
{
    mesh_packet_t packet = {.type=MESH_TYPE_ACK, .message_id=id};
    snprintf(packet.source, sizeof(packet.source), "%s", local_id);
    snprintf(packet.destination, sizeof(packet.destination), "%s", source);
    tx_item_t item = {.message_id=id, .type=MESH_TYPE_ACK}; size_t n=0;
    if (!mesh_packet_serialize(&packet, item.bytes, sizeof(item.bytes), &n)) return false;
    item.length = (uint16_t)n;
    if (xQueueSend(s_ack_queue, &item, 0) != pdTRUE) { ++s_ack_queue_overflows; printf("[ACK] Queue full; ACK dropped (%u total)\n", (unsigned)s_ack_queue_overflows); return false; }
    printf("[ACK] Queued for %s\n", source); return true;
}

static void mesh_on_ack(const mesh_packet_t *packet, const char *local_id)
{
    xSemaphoreTake(s_manager_mutex, portMAX_DELAY);
    uint32_t local_handle=0;bool matched = mesh_manager_ack(&s_message_manager, local_id, packet,&local_handle);
    xSemaphoreGive(s_manager_mutex);
    if (matched) { if(local_handle)mesh_web_delivered(local_handle); printf("[ACK] Received from %s; message ID %u; delivery confirmed\n", packet->source, (unsigned)packet->message_id); }
}

/* ============================================================
 * SPI REGISTER ACCESS
 * ============================================================ */

static uint32_t s_spi_error_count;

/* A transient bus error must not panic the node and lose RAM history. */
static esp_err_t sx127x_transmit(spi_transaction_t *transaction)
{
    esp_err_t err = spi_device_transmit(s_lora_spi, transaction);

    if (err != ESP_OK && (++s_spi_error_count & 63U) == 1U) {
        printf("[SPI ERROR] Radio transfer failed: %s (%u total)\n",
               esp_err_to_name(err), (unsigned)s_spi_error_count);
    }

    return err;
}

static void sx127x_write_reg(uint8_t address, uint8_t value)
{
    uint8_t tx[2] = {
        (uint8_t)(address | 0x80),
        value
    };

    spi_transaction_t transaction = {
        .length = sizeof(tx) * 8,
        .tx_buffer = tx
    };

    (void)sx127x_transmit(&transaction);
}

static uint8_t sx127x_read_reg(uint8_t address)
{
    uint8_t tx[2] = {
        (uint8_t)(address & 0x7F),
        0x00
    };

    uint8_t rx[2] = {0};

    spi_transaction_t transaction = {
        .length = sizeof(tx) * 8,
        .tx_buffer = tx,
        .rx_buffer = rx
    };

    if (sx127x_transmit(&transaction) != ESP_OK) {
        /* 0 reads as "no IRQ pending", which is the safe fallback here. */
        return 0;
    }

    return rx[1];
}

static void sx127x_write_fifo(
    const uint8_t *data,
    size_t length
)
{
    if (length == 0 || length > LORA_MAX_PAYLOAD) {
        return;
    }

    uint8_t tx[LORA_MAX_PAYLOAD + 1];

    tx[0] = REG_FIFO | 0x80;
    memcpy(&tx[1], data, length);

    spi_transaction_t transaction = {
        .length = (length + 1) * 8,
        .tx_buffer = tx
    };

    (void)sx127x_transmit(&transaction);
}

static void sx127x_read_fifo(
    uint8_t *data,
    size_t length
)
{
    if (length == 0 || length > LORA_MAX_PAYLOAD) {
        return;
    }

    uint8_t tx[LORA_MAX_PAYLOAD + 1] = {0};
    uint8_t rx[LORA_MAX_PAYLOAD + 1] = {0};

    tx[0] = REG_FIFO & 0x7F;

    spi_transaction_t transaction = {
        .length = (length + 1) * 8,
        .tx_buffer = tx,
        .rx_buffer = rx
    };

    if (sx127x_transmit(&transaction) != ESP_OK) {
        return;
    }

    /* The first received byte corresponds to the address phase. */
    memcpy(data, &rx[1], length);
}

static void sx127x_set_mode(uint8_t mode)
{
    sx127x_write_reg(
        REG_OP_MODE,
        OP_MODE_LONG_RANGE | OP_MODE_LOW_FREQ | mode
    );
}

static uint32_t lora_tx_timeout_ms(size_t payload_length)
{
    /* Semtech time-on-air calculation, with low-data-rate optimization off. */
    const double symbol_seconds =
        (double)(1U << LORA_SPREADING_FACTOR) / LORA_BANDWIDTH_HZ;
    const double numerator =
        8.0 * payload_length - 4.0 * LORA_SPREADING_FACTOR + 28.0 + 16.0;
    const double denominator = 4.0 * LORA_SPREADING_FACTOR;
    double payload_symbols = 8.0;

    if (numerator > 0.0) {
        double groups = (numerator + denominator - 1.0) / denominator;
        payload_symbols += groups * LORA_CODING_RATE_DENOM;
    }

    double airtime_ms =
        (LORA_PREAMBLE_SYMBOLS + 4.25 + payload_symbols) * symbol_seconds * 1000.0;
    return (uint32_t)airtime_ms + LORA_TX_TIMEOUT_MARGIN_MS;
}

/* ============================================================
 * RADIO INITIALIZATION
 * ============================================================ */

static esp_err_t lora_init(void)
{
    printf("\n[INIT] Configuring ESP32-S3 SPI and SX1278...\n");

    /* Configure the active-low radio reset pin. */
    gpio_config_t reset_config = {
        .pin_bit_mask = (1ULL << LORA_RST_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };

    ESP_ERROR_CHECK(gpio_config(&reset_config));

    gpio_set_level(LORA_RST_GPIO, 0);
    vTaskDelay(pdMS_TO_TICKS(10));

    gpio_set_level(LORA_RST_GPIO, 1);
    vTaskDelay(pdMS_TO_TICKS(20));

    /* Initialize SPI2 with the pins selected for MeshRoom. */
    spi_bus_config_t bus_config = {
        .mosi_io_num = LORA_MOSI_GPIO,
        .miso_io_num = LORA_MISO_GPIO,
        .sclk_io_num = LORA_SCK_GPIO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = LORA_MAX_PAYLOAD + 1
    };

    ESP_ERROR_CHECK(
        spi_bus_initialize(
            SPI2_HOST,
            &bus_config,
            SPI_DMA_DISABLED
        )
    );

    spi_device_interface_config_t device_config = {
        .clock_speed_hz = LORA_SPI_CLOCK_HZ,
        .mode = 0,
        .spics_io_num = LORA_NSS_GPIO,
        .queue_size = 1
    };

    ESP_ERROR_CHECK(
        spi_bus_add_device(
            SPI2_HOST,
            &device_config,
            &s_lora_spi
        )
    );

    /*
     * Register 0x42 is the SX127x version register.
     * A value of 0x12 is expected for the SX127x family.
     */
    s_radio_version = sx127x_read_reg(REG_VERSION);

    printf("[INIT] Radio version register: 0x%02X\n",
           s_radio_version);

    if (s_radio_version != 0x12) {
        printf("[ERROR] Unexpected radio version.\n");
        printf("[ERROR] Check 3V3, GND, SCK, MOSI, MISO, NSS and RST.\n");
        return ESP_FAIL;
    }

    /*
     * Switch from FSK sleep to LoRa sleep.
     * LoRa mode must be selected while the device is asleep.
     * Bit 3 selects the low-frequency band for 433 MHz.
     */
    sx127x_write_reg(REG_OP_MODE, MODE_SLEEP);
    vTaskDelay(pdMS_TO_TICKS(10));

    sx127x_write_reg(
        REG_OP_MODE,
        OP_MODE_LONG_RANGE | OP_MODE_LOW_FREQ | MODE_SLEEP
    );
    vTaskDelay(pdMS_TO_TICKS(10));

    sx127x_set_mode(MODE_STANDBY);

    /* Set the RF frequency using the SX127x 32 MHz oscillator. */
    const uint32_t frf =
        (uint32_t)(((uint64_t)LORA_FREQUENCY_HZ << 19)
                   / 32000000ULL);

    sx127x_write_reg(REG_FRF_MSB, (uint8_t)(frf >> 16));
    sx127x_write_reg(REG_FRF_MID, (uint8_t)(frf >> 8));
    sx127x_write_reg(REG_FRF_LSB, (uint8_t)frf);

    /*
     * PA_BOOST output power setting:
     * 0x88 corresponds to approximately +10 dBm.
     * This is deliberately below the module's maximum output.
     */
    sx127x_write_reg(REG_PA_CONFIG, 0x88);

    /* LNA: maximum gain setting and receive boost. */
    sx127x_write_reg(REG_LNA, 0x23);

    /* FIFO configuration. */
    sx127x_write_reg(REG_FIFO_TX_BASE_ADDR, 0x00);
    sx127x_write_reg(REG_FIFO_RX_BASE_ADDR, 0x00);
    sx127x_write_reg(REG_FIFO_ADDR_PTR, 0x00);

    /*
     * LoRa settings:
     * Bandwidth       = 125 kHz
     * Coding rate     = 4/5
     * Header          = explicit
     * Spreading factor= 7
     * Payload CRC     = enabled
     */
    sx127x_write_reg(REG_MODEM_CONFIG_1, 0x72);
    sx127x_write_reg(REG_MODEM_CONFIG_2, 0x74);
    sx127x_write_reg(REG_MODEM_CONFIG_3, 0x04);

    /* Preamble length: 8 symbols. */
    sx127x_write_reg(REG_PREAMBLE_MSB, 0x00);
    sx127x_write_reg(REG_PREAMBLE_LSB, 0x08);

    /*
     * Private-network sync word.
     * Both testing nodes must use the same value.
     */
    sx127x_write_reg(REG_SYNC_WORD, 0x12);

    /* SF7 detection settings. */
    sx127x_write_reg(REG_DETECT_OPTIMIZE, 0x03);
    sx127x_write_reg(REG_DETECTION_THRESHOLD, 0x0A);

    /* Unmask IRQ flags. This test checks the flags through SPI. */
    sx127x_write_reg(REG_IRQ_FLAGS_MASK, 0x00);
    sx127x_write_reg(REG_IRQ_FLAGS, 0xFF);

    /* Begin continuous reception. */
    sx127x_set_mode(MODE_RX_CONTINUOUS);

    printf("[INIT] SX1278 initialized successfully.\n");
    printf("[INIT] Frequency: 433 MHz\n");
    printf("[INIT] SF7 / BW125 / CR4/5 / CRC enabled\n");
    printf("[INIT] TX power setting: approximately +10 dBm\n");

    return ESP_OK;
}

/* ============================================================
 * PACKET TRANSMISSION
 * ============================================================ */

static bool lora_send_packet(
    const uint8_t *packet,
    size_t length
)
{
    if (length == 0 || length > LORA_MAX_PAYLOAD) {
        printf("[TX ERROR] Invalid packet length: %u\n",
               (unsigned int)length);
        return false;
    }

    /* The radio task is the only SPI owner; hold standby through FIFO setup. */
    sx127x_set_mode(MODE_STANDBY);

    /* Clear old IRQ flags before beginning transmission. */
    /* W1C all stale IRQs before this new TX; no new TX flag exists yet. */
    sx127x_write_reg(REG_IRQ_FLAGS, 0xFF);

    sx127x_write_reg(REG_FIFO_ADDR_PTR, 0x00);
    sx127x_write_fifo(packet, length);
    sx127x_write_reg(REG_PAYLOAD_LENGTH, (uint8_t)length);

    /* TxDone is unmasked; other IRQs remain masked only by their consumer. */
    sx127x_set_mode(MODE_TX);
    printf("[TX] Started; timeout %u ms\n",
           (unsigned int)lora_tx_timeout_ms(length));

    bool tx_done = false;
    const TickType_t started = xTaskGetTickCount();
    const TickType_t timeout_ticks = pdMS_TO_TICKS(lora_tx_timeout_ms(length));

    while ((xTaskGetTickCount() - started) < timeout_ticks) {
        uint8_t flags = sx127x_read_reg(REG_IRQ_FLAGS);

        if (flags & IRQ_TX_DONE) {
            /* W1C: clear only the flag just observed, after processing it. */
            sx127x_write_reg(REG_IRQ_FLAGS, IRQ_TX_DONE);
            tx_done = true;
            break;
        }

        vTaskDelay(pdMS_TO_TICKS(LORA_TX_POLL_INTERVAL_MS));
    }

    if (tx_done) {
        printf("[TX] TxDone detected\n");
        sx127x_set_mode(MODE_STANDBY);
        sx127x_set_mode(MODE_RX_CONTINUOUS);
        return true;
    }

    uint8_t flags = sx127x_read_reg(REG_IRQ_FLAGS);
    uint8_t op_mode = sx127x_read_reg(REG_OP_MODE);
    printf("[TX TIMEOUT] IRQ flags=0x%02X opmode=0x%02X\n",
           flags, op_mode);

    /* A final sample closes the boundary race with the timeout tick. */
    if (flags & IRQ_TX_DONE) {
        sx127x_write_reg(REG_IRQ_FLAGS, IRQ_TX_DONE);
        printf("[TX] TxDone detected at timeout boundary\n");
        sx127x_set_mode(MODE_STANDBY);
        sx127x_set_mode(MODE_RX_CONTINUOUS);
        return true;
    }

    /* Controlled recovery: stop TX, clear only observed pending flags, resume RX. */
    sx127x_set_mode(MODE_STANDBY);
    if (flags != 0) {
        sx127x_write_reg(REG_IRQ_FLAGS, flags);
    }
    sx127x_set_mode(MODE_RX_CONTINUOUS);
    printf("[TX RECOVERY] Returned to continuous RX\n");

    return false;
}

/* ============================================================
 * RECEIVED MESSAGE HANDLING
 * ============================================================ */

static void handle_received_packet(
    const uint8_t *packet,
    size_t length,
    int rssi_dbm
)
{
    static uint32_t malformed_count;
    mesh_packet_t parsed;
    char local_id[MESH_NODE_ID_LEN + 1];
    mesh_parse_result_t parse_result=mesh_packet_parse(packet, length, &parsed);
    if (parse_result != MESH_PARSE_OK) {
        static uint32_t old_version_count;
        if(parse_result==MESH_PARSE_VERSION && length>0 && packet[0]==1){
            if((old_version_count++ & 63U)==0)printf("[RX] Version-1 packet rejected; both nodes must use protocol v2 (%u observed)\n",(unsigned)old_version_count);
            return;
        }
        if ((malformed_count++ & 63U) == 0) printf("[RX] Malformed packet ignored (%u observed)\n", (unsigned)malformed_count);
        return;
    }
    copy_node_id(local_id);
    if (mesh_node_id_equal(parsed.source, local_id)) return;
    if (parsed.type == MESH_TYPE_ACK) {
        if (mesh_node_id_equal(parsed.destination, local_id)) mesh_on_ack(&parsed, local_id);
        return;
    }
    bool broadcast = mesh_node_id_is_broadcast(parsed.destination);
    if (!broadcast && !mesh_node_id_equal(parsed.destination, local_id)) return;
    mesh_duplicate_decision_t decision = mesh_duplicate_decide(&s_duplicates, parsed.source, parsed.message_id, broadcast);
    static uint32_t accepted_count;
    static uint32_t duplicate_count;
    if (decision.deliver) {
        mesh_data_view_t message;
        if (!mesh_data_payload_decode(parsed.payload, parsed.payload_length, &message)) return;
        char received_name[MESH_MAX_NAME_BYTES+1],received_text[MESH_MAX_PAYLOAD];
        memcpy(received_name,message.name,message.name_length);received_name[message.name_length]=0;
        memcpy(received_text,message.text,message.text_length);received_text[message.text_length]=0;
        mesh_web_incoming(parsed.source,parsed.destination,received_name,received_text);
        duplicate_add(parsed.source, parsed.message_id);
        /* Contents stay out of the log; one bounded line per 64 accepted. */
        if (((++accepted_count) & 63U) == 1U) {
            printf("[RX] %u messages accepted; last from %s, RSSI %d dBm\n",
                   (unsigned)accepted_count, parsed.source, rssi_dbm);
        }
    } else if (decision.acknowledge) {
        if (((++duplicate_count) & 63U) == 1U) {
            printf("[RX] %u duplicate DATA ignored (ACK re-sent)\n", (unsigned)duplicate_count);
        }
    }
    if (decision.acknowledge) queue_ack(parsed.source, local_id, parsed.message_id);
}

/* ============================================================
 * RECEIVE POLLING
 * ============================================================ */

static void lora_poll_receive(void)
{
    uint8_t flags = sx127x_read_reg(REG_IRQ_FLAGS);

    if (!(flags & IRQ_RX_DONE)) {
        return;
    }

    /*
     * Pause reception while accessing the packet FIFO.
     * The packet bytes are copied before reception resumes.
     */
    sx127x_set_mode(MODE_STANDBY);

    if (flags & IRQ_PAYLOAD_CRC_ERROR) {
        static uint32_t crc_error_count;
        sx127x_write_reg(REG_IRQ_FLAGS, (uint8_t)(IRQ_RX_DONE | IRQ_PAYLOAD_CRC_ERROR));
        sx127x_set_mode(MODE_RX_CONTINUOUS);
        if ((crc_error_count++ & 63U) == 0) printf("[RX] Hardware CRC errors observed: %u\n", (unsigned)crc_error_count);
        if ((crc_error_count & 63U) == 0) {mesh_storage_diag_t diag={.code="radio_crc",.detail="hardware packet CRC error"};(void)mesh_storage_submit_diag_event(&diag);}
        return;
    }

    uint8_t length = sx127x_read_reg(REG_RX_NB_BYTES);
    uint8_t current_address =
        sx127x_read_reg(REG_FIFO_RX_CURRENT_ADDR);

    uint8_t packet[LORA_MAX_PAYLOAD + 1] = {0};

    if (length > 0) {
        sx127x_write_reg(REG_FIFO_ADDR_PTR, current_address);
        sx127x_read_fifo(packet, length);
        packet[length] = '\0';
    }

    sx127x_write_reg(REG_IRQ_FLAGS, flags & (IRQ_RX_DONE | IRQ_PAYLOAD_CRC_ERROR));
    sx127x_set_mode(MODE_RX_CONTINUOUS);

    /* At 433 MHz, use the low-frequency RSSI offset. */
    int rssi_dbm = (int)sx127x_read_reg(REG_PKT_RSSI_VALUE) - 164;

    if (length > 0) {
        handle_received_packet(packet, length, rssi_dbm);
    }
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

        mesh_packet_t packet = {
            .type = MESH_TYPE_DATA,
            .message_id = expired[i].message_id,
            .payload_length = expired[i].payload_length
        };
        snprintf(packet.source, sizeof(packet.source), "%s", expired[i].source);
        snprintf(packet.destination, sizeof(packet.destination), "%s", expired[i].destination);
        memcpy(packet.payload, expired[i].payload, expired[i].payload_length);

        /* Same message ID and local handle: the retry must not create a new
         * history record, so the web layer is not asked to reserve again. */
        tx_item_t item = {
            .message_id = expired[i].message_id,
            .local_handle = expired[i].local_handle,
            .type = MESH_TYPE_DATA,
            .awaiting_ack = true
        };

        size_t length = 0;
        if (!mesh_packet_serialize(&packet, item.bytes, sizeof(item.bytes), &length)) {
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

    s_radio_init_result = lora_init();
    xSemaphoreGive(s_radio_init_done);
    mesh_web_radio_state(s_radio_init_result == ESP_OK ? "Ready" : "Error", s_radio_version);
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
                           s_radio_version);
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
        lora_poll_receive();

        /* Turn expired ACK deadlines into a retry or a released slot. */
        mesh_expire_pending();

        tx_item_t item;
        bool have_data = xQueuePeek(s_data_queue, &item, 0) == pdTRUE;
        bool have_ack = xQueuePeek(s_ack_queue, &item, 0) == pdTRUE;
        QueueHandle_t selected = NULL;
        /* Count completed ACK attempts, not dequeues; three ACKs bound priority. */
        mesh_tx_kind_t tx_kind = mesh_tx_select(have_data, have_ack, s_consecutive_acks);
        if (tx_kind == MESH_TX_ACK) selected = s_ack_queue;
        else if (tx_kind == MESH_TX_DATA) selected = s_data_queue;
        if (selected && xQueueReceive(selected, &item, 0) == pdTRUE) {
            bool success = lora_send_packet(item.bytes, item.length);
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
    s_radio_init_done = xSemaphoreCreateBinary();
    s_manager_mutex = xSemaphoreCreateMutex();
    mesh_manager_init(&s_message_manager, esp_random());
    if (!s_data_queue || !s_ack_queue || !s_radio_init_done || !s_manager_mutex) {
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
    esp_err_t storage_result=mesh_storage_init(mesh_web_boot_id());
    if(storage_result!=ESP_OK)printf("[WARN] Persistent storage unavailable: %s; LoRa messaging remains enabled.\n",esp_err_to_name(storage_result));
    mesh_web_set_sender(mesh_send);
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
