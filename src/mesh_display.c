#include "mesh_display.h"

#if MESH_DEBUG_DISPLAY

#include <string.h>
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <time.h>

#include "app_state.h"
#include "esp_wifi.h"
#include "mesh_radio.h"
#include "mesh_rtc.h"
#include "mesh_storage.h"
#include "tasks/radio_task.h"

#define LCD_HOST SPI3_HOST
#define PIN_SCK  4
#define PIN_MOSI 5
#define PIN_CS   6
#define PIN_DC   7
#define PIN_RST  15
#define PIN_BL   16

static const char *TAG = "mesh_display";
static spi_device_handle_t s_spi = NULL;
static bool s_ready = false;
static bool s_setup_mode = false;
static SemaphoreHandle_t s_spi_mutex = NULL;

SemaphoreHandle_t mesh_display_spi_mutex(void)
{
    if (!s_spi_mutex) s_spi_mutex = xSemaphoreCreateMutex();
    return s_spi_mutex;
}

/* Minimal 5x7 font for ASCII 32..95 (space + digits/uppercase/punct). */
static const uint8_t font5x7[][5] = {
    {0x00,0x00,0x00,0x00,0x00}, /* space */
    {0x00,0x00,0x5F,0x00,0x00}, /* ! */
    {0x00,0x07,0x00,0x07,0x00}, /* " */
    {0x14,0x7F,0x14,0x7F,0x14}, /* # */
    {0x24,0x2A,0x7F,0x2A,0x12}, /* $ */
    {0x23,0x13,0x08,0x64,0x62}, /* % */
    {0x36,0x49,0x55,0x22,0x50}, /* & */
    {0x00,0x05,0x03,0x00,0x00}, /* ' */
    {0x00,0x1C,0x22,0x41,0x00}, /* ( */
    {0x00,0x41,0x22,0x1C,0x00}, /* ) */
    {0x14,0x08,0x3E,0x08,0x14}, /* * */
    {0x08,0x08,0x3E,0x08,0x08}, /* + */
    {0x00,0x50,0x30,0x00,0x00}, /* , */
    {0x08,0x08,0x08,0x08,0x08}, /* - */
    {0x00,0x60,0x60,0x00,0x00}, /* . */
    {0x20,0x10,0x08,0x04,0x02}, /* / */
    {0x3E,0x51,0x49,0x45,0x3E}, /* 0 */
    {0x00,0x42,0x7F,0x40,0x00}, /* 1 */
    {0x42,0x61,0x51,0x49,0x46}, /* 2 */
    {0x21,0x41,0x45,0x4B,0x31}, /* 3 */
    {0x18,0x14,0x12,0x7F,0x10}, /* 4 */
    {0x27,0x45,0x45,0x45,0x39}, /* 5 */
    {0x3C,0x4A,0x49,0x49,0x30}, /* 6 */
    {0x01,0x71,0x09,0x05,0x03}, /* 7 */
    {0x36,0x49,0x49,0x49,0x36}, /* 8 */
    {0x06,0x49,0x49,0x29,0x1E}, /* 9 */
    {0x00,0x36,0x36,0x00,0x00}, /* : */
    {0x00,0x56,0x36,0x00,0x00}, /* ; */
    {0x08,0x14,0x22,0x41,0x00}, /* < */
    {0x14,0x14,0x14,0x14,0x14}, /* = */
    {0x00,0x41,0x22,0x14,0x08}, /* > */
    {0x02,0x01,0x51,0x09,0x06}, /* ? */
    {0x32,0x49,0x79,0x41,0x3E}, /* @ */
    {0x7E,0x11,0x11,0x11,0x7E}, /* A */
    {0x7F,0x49,0x49,0x49,0x36}, /* B */
    {0x3E,0x41,0x41,0x41,0x22}, /* C */
    {0x7F,0x41,0x41,0x22,0x1C}, /* D */
    {0x7F,0x49,0x49,0x49,0x41}, /* E */
    {0x7F,0x09,0x09,0x09,0x01}, /* F */
    {0x3E,0x41,0x49,0x49,0x7A}, /* G */
    {0x7F,0x08,0x08,0x08,0x7F}, /* H */
    {0x00,0x41,0x7F,0x41,0x00}, /* I */
    {0x20,0x40,0x41,0x3F,0x01}, /* J */
    {0x7F,0x08,0x14,0x22,0x41}, /* K */
    {0x7F,0x40,0x40,0x40,0x40}, /* L */
    {0x7F,0x02,0x0C,0x02,0x7F}, /* M */
    {0x7F,0x04,0x08,0x10,0x7F}, /* N */
    {0x3E,0x41,0x41,0x41,0x3E}, /* O */
    {0x7F,0x09,0x09,0x09,0x06}, /* P */
    {0x3E,0x41,0x51,0x21,0x5E}, /* Q */
    {0x7F,0x09,0x19,0x29,0x46}, /* R */
    {0x46,0x49,0x49,0x49,0x31}, /* S */
    {0x01,0x01,0x7F,0x01,0x01}, /* T */
    {0x3F,0x40,0x40,0x40,0x3F}, /* U */
    {0x1F,0x20,0x40,0x20,0x1F}, /* V */
    {0x3F,0x40,0x38,0x40,0x3F}, /* W */
    {0x63,0x14,0x08,0x14,0x63}, /* X */
    {0x07,0x08,0x70,0x08,0x07}, /* Y */
    {0x61,0x51,0x49,0x45,0x43}, /* Z */
    {0x00,0x7F,0x41,0x41,0x00}, /* [ */
    {0x02,0x04,0x08,0x10,0x20}, /* backslash */
    {0x00,0x41,0x41,0x7F,0x00}, /* ] */
    {0x04,0x02,0x01,0x02,0x04}, /* ^ */
    {0x40,0x40,0x40,0x40,0x40}, /* _ */
};

static void lcd_cmd(uint8_t c)
{
    gpio_set_level(PIN_DC, 0);
    spi_transaction_t t = { .length = 8, .tx_buffer = &c };
    spi_device_transmit(s_spi, &t);
}

static void lcd_data(const void *data, size_t len)
{
    gpio_set_level(PIN_DC, 1);
    spi_transaction_t t = { .length = len * 8, .tx_buffer = data };
    spi_device_transmit(s_spi, &t);
}

static void lcd_reset(void)
{
    gpio_set_level(PIN_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(50));
    gpio_set_level(PIN_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(120));
}

static void set_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
    uint8_t b[4];
    lcd_cmd(0x2A);
    b[0]=x0>>8; b[1]=x0; b[2]=x1>>8; b[3]=x1; lcd_data(b,4);
    lcd_cmd(0x2B);
    b[0]=y0>>8; b[1]=y0; b[2]=y1>>8; b[3]=y1; lcd_data(b,4);
    lcd_cmd(0x2C);
}

static void fill_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color)
{
    if (w == 0 || h == 0) return;
    uint16_t buf[64];
    for (int i = 0; i < 64; i++) buf[i] = color;
    set_window(x, y, x + w - 1, y + h - 1);
    uint32_t total = (uint32_t)w * h;
    while (total > 0) {
        size_t chunk = total > 64 ? 64 : total;
        lcd_data(buf, chunk * 2);
        total -= chunk;
    }
}

static void draw_big_char(uint16_t x, uint16_t y, char ch, uint16_t fg, int scale)
{
    if (ch < 32 || ch > 95) ch = '?';
    const uint8_t *g = font5x7[ch - 32];
    for (int col = 0; col < 5; col++) {
        uint8_t line = g[col];
        for (int row = 0; row < 7; row++) {
            if (line & (1 << row)) fill_rect(x + col * scale, y + row * scale, scale, scale, fg);
        }
    }
}

static void draw_big_centered(const char *s, uint16_t y, int scale)
{
    int len = (int)strlen(s);
    int char_w = 6 * scale;
    int total = len * char_w - scale;
    int x = (320 - total) / 2;
    if (x < 0) x = 0;
    while (*s) {
        draw_big_char((uint16_t)x, y, *s, 0xFFFF, scale);
        x += char_w;
        s++;
    }
}

static void display_setup_screen(void)
{
    if (!s_ready) return;
    SemaphoreHandle_t m = mesh_display_spi_mutex();
    if (m) xSemaphoreTake(m, portMAX_DELAY);
    fill_rect(0, 0, 320, 240, 0x0000);
    draw_big_centered("CONFIGURE", 60, 4);
    draw_big_centered("THE NODE", 140, 4);
    if (m) xSemaphoreGive(m);
}

/* One window and seven row writes per character. The old code drew each pixel
 * with its own window command, about 40 SPI transactions per glyph, which made
 * a full redraw take longer than the radio loop could spare. */
static void draw_char(uint16_t x, uint16_t y, char ch, uint16_t fg, uint16_t bg)
{
    if (ch < 32 || ch > 95) ch = '?';
    const uint8_t *g = font5x7[ch - 32];
    uint16_t row_pixels[6];
    row_pixels[5] = bg; /* one column of spacing */
    set_window(x, y, x + 5, y + 6);
    for (int row = 0; row < 7; row++) {
        for (int col = 0; col < 5; col++)
            row_pixels[col] = (g[col] & (1 << row)) ? fg : bg;
        lcd_data(row_pixels, sizeof row_pixels);
    }
}

static void draw_text(uint16_t x, uint16_t y, const char *s, uint16_t fg, uint16_t bg)
{
    while (*s) {
        draw_char(x, y, *s, fg, bg);
        x += 6;
        s++;
        if (x > 300) break;
    }
}

static void display_refresh_task(void *arg);

int mesh_display_init(void)
{
    if (s_ready) return 0;

    SemaphoreHandle_t m = mesh_display_spi_mutex();
    if (m) xSemaphoreTake(m, portMAX_DELAY);

    gpio_config_t io = { .pin_bit_mask = (1ULL << PIN_DC) | (1ULL << PIN_RST) | (1ULL << PIN_BL),
                         .mode = GPIO_MODE_OUTPUT, .pull_up_en = 0, .pull_down_en = 0, .intr_type = GPIO_INTR_DISABLE };
    gpio_config(&io);

    spi_bus_config_t bus = { .mosi_io_num = PIN_MOSI, .miso_io_num = 17,
                             .sclk_io_num = PIN_SCK, .quadwp_io_num = -1, .quadhd_io_num = -1,
                             .max_transfer_sz = 4096 };
    esp_err_t err = spi_bus_initialize(LCD_HOST, &bus, SPI_DMA_CH_AUTO);
    if (err == ESP_ERR_INVALID_STATE) err = ESP_OK; /* bus already init (e.g. SD card) */
    if (err != ESP_OK) { if (m) xSemaphoreGive(m); ESP_LOGW(TAG, "spi bus init failed: %s", esp_err_to_name(err)); return err; }

    spi_device_interface_config_t dev = { .clock_speed_hz = 20 * 1000 * 1000,
                                         .mode = 0, .spics_io_num = PIN_CS,
                                         .queue_size = 7, .flags = 0 };
    err = spi_bus_add_device(LCD_HOST, &dev, &s_spi);
    if (err != ESP_OK) { if (m) xSemaphoreGive(m); ESP_LOGW(TAG, "spi add dev failed: %s", esp_err_to_name(err)); return err; }

    lcd_reset();

    /* ILI9341 init sequence */
    lcd_cmd(0x01); vTaskDelay(pdMS_TO_TICKS(120));
    lcd_cmd(0x11); vTaskDelay(pdMS_TO_TICKS(120));
    lcd_cmd(0x3A); { uint8_t d = 0x55; lcd_data(&d, 1); }
    lcd_cmd(0x36); { uint8_t d = 0xE8; lcd_data(&d, 1); } /* landscape, 180 deg */
    lcd_cmd(0x29); vTaskDelay(pdMS_TO_TICKS(50));

    gpio_set_level(PIN_BL, 1);
    fill_rect(0, 0, 320, 240, 0x0000);
    s_ready = true;
    if (m) xSemaphoreGive(m);
    xTaskCreate(display_refresh_task, "mesh_display", 4096, NULL, 4, NULL);
    ESP_LOGI(TAG, "display ready");
    return 0;
}

void mesh_display_status(const char *l1, const char *l2, const char *l3, const char *l4)
{
    if (!s_ready) return;
    SemaphoreHandle_t m = mesh_display_spi_mutex();
    if (m) xSemaphoreTake(m, portMAX_DELAY);
    fill_rect(0, 0, 320, 240, 0x0000);
    uint16_t y = 4;
    if (l1) { draw_text(4, y, l1, 0xFFFF, 0x0000); y += 10; }
    if (l2) { draw_text(4, y, l2, 0xFFFF, 0x0000); y += 10; }
    if (l3) { draw_text(4, y, l3, 0xFFFF, 0x0000); y += 10; }
    if (l4) { draw_text(4, y, l4, 0xFFFF, 0x0000); y += 10; }
    if (m) xSemaphoreGive(m);
}

void mesh_display_message(const char *text)
{
    if (!s_ready || !text) return;
    SemaphoreHandle_t m = mesh_display_spi_mutex();
    if (m) xSemaphoreTake(m, portMAX_DELAY);
    fill_rect(0, 220, 320, 20, 0x0000);
    draw_text(4, 222, text, 0x07E0, 0x0000);
    if (m) xSemaphoreGive(m);
}

void mesh_display_set_setup_mode(bool enabled)
{
    s_setup_mode = enabled;
    if (s_ready && enabled) display_setup_screen();
}

void mesh_display_refresh(void)
{
    if (!s_ready) return;
    if (s_setup_mode) { display_setup_screen(); return; }
    char line1[32], line2[32], line3[32], line4[32];
    char node_id[MESH_NODE_ID_LEN + 1];
    copy_node_id(node_id);

    uint32_t epoch = 0;
    if (mesh_rtc_read(&epoch)) {
        time_t t = (time_t)epoch;
        struct tm tm;
        gmtime_r(&t, &tm);
        int hour12 = tm.tm_hour % 12;
        if (hour12 == 0) hour12 = 12;
        snprintf(line1, sizeof(line1), "NODE %s %d:%02d %s", node_id, hour12, tm.tm_min, tm.tm_hour < 12 ? "AM" : "PM");
    } else {
        snprintf(line1, sizeof(line1), "NODE %s RTC N/A", node_id);
    }

    wifi_sta_list_t stations = {0};
    uint8_t peers = 0;
    if (esp_wifi_ap_get_sta_list(&stations) == ESP_OK) peers = stations.num;
    snprintf(line2, sizeof(line2), "AP 192.168.4.1 PEERS %u", (unsigned)peers);

    uint8_t version = 0;
    if (mesh_radio()) version = mesh_radio()->version();
    const char *radio_state = radio_task_ready() ? "READY" : (version ? "INIT" : "NOT READY");
    snprintf(line3, sizeof(line3), "RADIO %s 0x%02X RSSI %d", radio_state, version, s_last_rssi);

    mesh_storage_status_t st;
    mesh_storage_status(&st);
    if (st.mounted) {
        double gb = (double)st.free_bytes / (1024.0 * 1024.0 * 1024.0);
        snprintf(line4, sizeof(line4), "SD FREE %.2f GB", gb);
    } else {
        snprintf(line4, sizeof(line4), "SD NOT MOUNTED");
    }

    mesh_display_status(line1, line2, line3, line4);

    char msg[200];
    snprintf(msg, sizeof(msg), "RX %s | TX %s", s_last_rx_msg, s_last_tx_msg);
    mesh_display_message(msg);
}

static void display_refresh_task(void *arg)
{
    (void)arg;
    while (1) {
        if (s_setup_mode) display_setup_screen();
        else mesh_display_refresh();
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

#endif /* MESH_DEBUG_DISPLAY */