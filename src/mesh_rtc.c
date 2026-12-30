#include "mesh_rtc.h"

#include "driver/i2c_master.h"
#include "esp_log.h"

#define MESH_RTC_SDA_GPIO 8
#define MESH_RTC_SCL_GPIO 9
#define MESH_RTC_ADDRESS 0x68
#define MESH_RTC_TIMEOUT_MS 100

static const char *TAG = "mesh_rtc";
static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_device;
static bool s_probed;
static bool s_present;

static bool rtc_ready(void)
{
    if (!s_probed) {
        s_probed = true;
        i2c_master_bus_config_t bus = {
            .i2c_port = I2C_NUM_0,
            .sda_io_num = MESH_RTC_SDA_GPIO,
            .scl_io_num = MESH_RTC_SCL_GPIO,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .flags.enable_internal_pullup = true,
        };
        if (i2c_new_master_bus(&bus, &s_bus) != ESP_OK) {
            ESP_LOGW(TAG, "I2C bus unavailable; time stays phone-provided");
            return false;
        }
        i2c_device_config_t device = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = MESH_RTC_ADDRESS,
            .scl_speed_hz = 100000,
        };
        if (i2c_master_bus_add_device(s_bus, &device, &s_device) != ESP_OK) return false;
        s_present = i2c_master_probe(s_bus, MESH_RTC_ADDRESS, MESH_RTC_TIMEOUT_MS) == ESP_OK;
        if (!s_present) ESP_LOGI(TAG, "no DS3231 at 0x%02X; time stays phone-provided", MESH_RTC_ADDRESS);
    }
    return s_present;
}

#define MESH_RTC_STATUS_REG 0x0F
#define MESH_RTC_STATUS_OSF 0x80

static bool rtc_read_regs(uint8_t reg, uint8_t *buf, size_t len)
{
    if (i2c_master_transmit(s_device, &reg, 1, MESH_RTC_TIMEOUT_MS) != ESP_OK) return false;
    return i2c_master_receive(s_device, buf, len, MESH_RTC_TIMEOUT_MS) == ESP_OK;
}

bool mesh_rtc_present(void)
{
    return rtc_ready();
}

bool mesh_rtc_write(uint32_t epoch)
{
    if (!rtc_ready() || !s_device) return false;
    uint8_t regs[7];
    if (!mesh_rtc_regs_from_epoch(epoch, regs)) return false;
    uint8_t buffer[8];
    buffer[0] = 0;
    for (unsigned i = 0; i < 7; ++i) buffer[i + 1] = regs[i];
    if (i2c_master_transmit(s_device, buffer, sizeof buffer, MESH_RTC_TIMEOUT_MS) != ESP_OK)
        return false;
    /* Clear the oscillator-stop flag so the next boot trusts the new time. */
    uint8_t status = 0;
    if (!rtc_read_regs(MESH_RTC_STATUS_REG, &status, 1)) return false;
    if ((status & MESH_RTC_STATUS_OSF) == 0) return true;
    uint8_t clear[2] = { MESH_RTC_STATUS_REG, (uint8_t)(status & ~MESH_RTC_STATUS_OSF) };
    return i2c_master_transmit(s_device, clear, sizeof clear, MESH_RTC_TIMEOUT_MS) == ESP_OK;
}

bool mesh_rtc_read(uint32_t *epoch)
{
    if (!epoch) return false;
    if (!rtc_ready() || !s_device) return false;
    uint8_t regs[7], status = 0;
    if (!rtc_read_regs(0, regs, sizeof regs)) return false;
    if (!rtc_read_regs(MESH_RTC_STATUS_REG, &status, 1)) return false;
    if (status & MESH_RTC_STATUS_OSF) {
        ESP_LOGW(TAG, "DS3231 oscillator was stopped; time ignored until set");
        return false;
    }
    if (!mesh_rtc_epoch_from_regs(regs, epoch)) {
        ESP_LOGW(TAG, "DS3231 returned an invalid date; ignored");
        return false;
    }
    return true;
}
