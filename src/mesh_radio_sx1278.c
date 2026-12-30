/*
 * SX1278 radio transport backend.
 *
 * Everything SPI-facing lives here; main.c talks to mesh_radio.h only. DIO0 is
 * wired but unused: RX is polled through the IRQ registers.
 */

#include <stdio.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "mesh_radio.h"
#include "mesh_protocol.h"
#include "mesh_storage.h"

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_err.h"
#include "nvs.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* ---------- Hardware pins: ESP32-S3 ---------- */

#define LORA_SCK_GPIO       GPIO_NUM_12
#define LORA_MISO_GPIO      GPIO_NUM_13
#define LORA_MOSI_GPIO      GPIO_NUM_11
#define LORA_NSS_GPIO       GPIO_NUM_10
#define LORA_RST_GPIO       GPIO_NUM_14

/* DIO0 is connected to GPIO21, but not used by this polling driver. */
#define LORA_DIO0_GPIO      GPIO_NUM_21

/* ---------- Radio configuration ---------- */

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
static spi_device_handle_t s_lora_spi;
static uint8_t s_radio_version;
static mesh_radio_settings_t s_settings = { MESH_RADIO_DEFAULT_FREQ, MESH_RADIO_DEFAULT_POWER };

/* Frequency and power come from NVS so the operator can set them over USB; the
 * driver is the only writer. A stored value outside the legal set is ignored
 * rather than applied. */
static void settings_load(void)
{
    nvs_handle_t h = 0;
    if (nvs_open("meshroom", NVS_READONLY, &h) != ESP_OK) return;
    uint32_t frequency = s_settings.frequency_hz;
    uint8_t power = s_settings.power_dbm;
    (void)nvs_get_u32(h, "radio_freq", &frequency);
    (void)nvs_get_u8(h, "radio_power", &power);
    nvs_close(h);
    mesh_radio_settings_t stored = { frequency, power };
    if (mesh_radio_settings_valid(&stored)) s_settings = stored;
    else printf("[INIT] Stored radio settings rejected; using defaults\n");
}

static bool settings_get(mesh_radio_settings_t *out)
{
    if (out) *out = s_settings;
    return true;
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
    settings_load();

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
        (uint32_t)(((uint64_t)s_settings.frequency_hz << 19)
                   / 32000000ULL);

    sx127x_write_reg(REG_FRF_MSB, (uint8_t)(frf >> 16));
    sx127x_write_reg(REG_FRF_MID, (uint8_t)(frf >> 8));
    sx127x_write_reg(REG_FRF_LSB, (uint8_t)frf);

    /* PA_BOOST selects the boost pin and Pout = 2 + value, so 0x88 is +10 dBm
     * and 0x8F is the +17 dBm ceiling this module is rated for. */
    sx127x_write_reg(REG_PA_CONFIG, (uint8_t)(0x80 | (s_settings.power_dbm - 2)));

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
    printf("[INIT] Frequency: %u Hz\n", (unsigned)s_settings.frequency_hz);
    printf("[INIT] SF7 / BW125 / CR4/5 / CRC enabled\n");
    printf("[INIT] TX power setting: %u dBm\n", (unsigned)s_settings.power_dbm);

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
 * RECEIVE POLLING
 * ============================================================ */

/* One pending frame, or false. CRC errors and oversized frames are dropped
 * here; the mesh layer never sees a partial packet. */
static bool sx1278_poll(uint8_t *payload, size_t capacity, size_t *length, int *rssi_dbm)
{
    uint8_t flags = sx127x_read_reg(REG_IRQ_FLAGS);

    if (!(flags & IRQ_RX_DONE)) {
        return false;
    }

    /* Pause reception while the FIFO is read, then copy the bytes out. */
    sx127x_set_mode(MODE_STANDBY);

    if (flags & IRQ_PAYLOAD_CRC_ERROR) {
        static uint32_t crc_error_count;
        sx127x_write_reg(REG_IRQ_FLAGS, (uint8_t)(IRQ_RX_DONE | IRQ_PAYLOAD_CRC_ERROR));
        sx127x_set_mode(MODE_RX_CONTINUOUS);
        if ((crc_error_count++ & 63U) == 0) printf("[RX] Hardware CRC errors observed: %u\n", (unsigned)crc_error_count);
        if ((crc_error_count & 63U) == 0) {mesh_storage_diag_t diag={.code="radio_crc",.detail="hardware packet CRC error"};(void)mesh_storage_submit_diag_event(&diag);}
        return false;
    }

    uint8_t frame[LORA_MAX_PAYLOAD];
    const uint8_t frame_length = sx127x_read_reg(REG_RX_NB_BYTES);
    const uint8_t current_address = sx127x_read_reg(REG_FIFO_RX_CURRENT_ADDR);

    if (frame_length > 0) {
        sx127x_write_reg(REG_FIFO_ADDR_PTR, current_address);
        sx127x_read_fifo(frame, frame_length);
    }

    sx127x_write_reg(REG_IRQ_FLAGS, flags & (IRQ_RX_DONE | IRQ_PAYLOAD_CRC_ERROR));
    sx127x_set_mode(MODE_RX_CONTINUOUS);

    /* At 433 MHz, use the low-frequency RSSI offset. */
    *rssi_dbm = (int)sx127x_read_reg(REG_PKT_RSSI_VALUE) - 164;

    if (frame_length == 0 || frame_length > capacity) {
        static uint32_t dropped_count;
        if ((dropped_count++ & 63U) == 0) printf("[RX] Frame of %u bytes dropped; buffer holds %u (%u total)\n",
                                                (unsigned)frame_length, (unsigned)capacity, (unsigned)dropped_count);
        return false;
    }

    memcpy(payload, frame, frame_length);
    *length = frame_length;
    return true;
}

/* ============================================================
 * TRANSPORT BACKEND
 * ============================================================ */

static uint8_t sx1278_version(void)
{
    return s_radio_version;
}

const mesh_radio_t *mesh_radio_sx1278(void)
{
    static const mesh_radio_t backend = {
        .name = "SX1278",
        .init = lora_init,
        .send = lora_send_packet,
        .poll = sx1278_poll,
        .version = sx1278_version,
        .settings = settings_get,
    };

    return &backend;
}
