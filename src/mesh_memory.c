#include "mesh_memory.h"

#include <stdio.h>
#include <string.h>
#include "esp_flash.h"
#include "esp_image_format.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_psram.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mesh_storage.h"

static volatile uint32_t s_alloc_failures;
static uint64_t s_last_log_us;
static uint32_t s_flash_size, s_app_address, s_app_size, s_image_size;

static void alloc_failed(size_t size, uint32_t caps, const char *function_name)
{
    (void)size; (void)caps; (void)function_name;
    __atomic_add_fetch(&s_alloc_failures, 1, __ATOMIC_RELAXED);
}

void mesh_memory_init(void)
{
    (void)heap_caps_register_failed_alloc_callback(alloc_failed);
    (void)esp_flash_get_size(NULL, &s_flash_size);
    const esp_partition_t *app = esp_ota_get_running_partition();
    if (app) {
        s_app_address = app->address;
        s_app_size = app->size;
        esp_partition_pos_t pos = {.offset = app->address, .size = app->size};
        esp_image_metadata_t image = {0};
        if (esp_image_get_metadata(&pos, &image) == ESP_OK) s_image_size = image.image_len;
    }
}

static size_t stack_watermark(const char *name)
{
    TaskHandle_t task = xTaskGetHandle(name);
    return task ? (size_t)uxTaskGetStackHighWaterMark(task) : 0;
}

static const char *reset_reason_name(esp_reset_reason_t reason)
{
    switch (reason) {
    case ESP_RST_POWERON: return "power_on";
    case ESP_RST_EXT: return "external";
    case ESP_RST_SW: return "software";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "interrupt_watchdog";
    case ESP_RST_TASK_WDT: return "task_watchdog";
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_DEEPSLEEP: return "deep_sleep";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_SDIO: return "sdio";
    default: return "other";
    }
}

static void memory_values(multi_heap_info_t *internal, multi_heap_info_t *psram,
                          uint32_t *flash_size, uint32_t *app_address,
                          uint32_t *app_size, uint32_t *image_size)
{
    heap_caps_get_info(internal, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    memset(psram, 0, sizeof(*psram));
    if (esp_psram_is_initialized())
        heap_caps_get_info(psram, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    *flash_size = s_flash_size;
    *app_address = s_app_address;
    *app_size = s_app_size;
    *image_size = s_image_size;
}

int mesh_memory_json(char *out, size_t capacity)
{
    if (!out || !capacity) return -1;
    multi_heap_info_t internal, psram;
    uint32_t flash_size, app_address, app_size, image_size;
    memory_values(&internal, &psram, &flash_size, &app_address, &app_size, &image_size);
    mesh_storage_status_t storage = {0};
    mesh_storage_status(&storage);
    size_t internal_total = internal.total_free_bytes + internal.total_allocated_bytes;
    int n = snprintf(out, capacity,
        "{\"flash\":{\"configured_bytes_estimate\":%llu,\"detected_bytes\":%u,\"app_address\":%u,\"app_partition_bytes\":%u,\"running_image_bytes\":%u},"
        "\"internal_heap\":{\"total_bytes\":%u,\"free_bytes\":%u,\"minimum_free_bytes\":%u,\"largest_free_block_bytes\":%u},"
        "\"psram\":{\"ok\":%s,\"total_bytes\":%u,\"free_bytes\":%u,\"minimum_free_bytes\":%u,\"largest_free_block_bytes\":%u},"
        "\"stack_high_water_bytes\":{\"main\":%u,\"radio\":%u,\"storage\":%u,\"httpd\":%u,\"web_store\":%u,\"cli\":%u,\"dns\":%u},"
        "\"allocation_failures\":%u,\"reset_reason\":\"%s\",\"message_storage_queue_depth\":%u}",
        (unsigned long long)CONFIG_ESPTOOLPY_FLASHSIZE_16MB * 16u * 1024u * 1024u,
        (unsigned)flash_size, (unsigned)app_address, (unsigned)app_size, (unsigned)image_size,
        (unsigned)internal_total, (unsigned)internal.total_free_bytes,
        (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        esp_psram_is_initialized() ? "true" : "false", (unsigned)esp_psram_get_size(),
        (unsigned)psram.total_free_bytes,
        (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT),
        (unsigned)stack_watermark("main"), (unsigned)stack_watermark("meshrooom_radio"),
        (unsigned)stack_watermark("mesh_sd"), (unsigned)stack_watermark("httpd"),
        (unsigned)stack_watermark("mesh_store"), (unsigned)stack_watermark("meshrooom_cli"),
        (unsigned)stack_watermark("mesh_dns"), (unsigned)__atomic_load_n(&s_alloc_failures, __ATOMIC_RELAXED),
        reset_reason_name(esp_reset_reason()), (unsigned)storage.queued_events);
    return n < 0 || (size_t)n >= capacity ? -1 : n;
}

void mesh_memory_log(void)
{
    uint64_t now = (uint64_t)esp_timer_get_time();
    if (s_last_log_us && now - s_last_log_us < 60000000ULL) return;
    s_last_log_us = now;
    multi_heap_info_t internal, psram;
    uint32_t flash_size, app_address, app_size, image_size;
    memory_values(&internal, &psram, &flash_size, &app_address, &app_size, &image_size);
    (void)app_address; (void)app_size; (void)image_size;
    ESP_LOGI("memory", "flash=%u psram.ok=%s psram.bytes=%u internal.free=%u psram.free=%u",
        (unsigned)flash_size, esp_psram_is_initialized() ? "true" : "false",
        (unsigned)esp_psram_get_size(), (unsigned)internal.total_free_bytes,
        (unsigned)psram.total_free_bytes);
}
