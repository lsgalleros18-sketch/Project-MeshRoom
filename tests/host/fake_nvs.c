#include "nvs.h"
#include "esp_random.h"

#include <stdio.h>
#include <string.h>

#define HOST_NVS_SLOTS 8

typedef struct {
    int used, has;
    char key[24];
    uint64_t staged, committed;
} slot_t;

static slot_t s_slots[HOST_NVS_SLOTS];
host_nvs_state_t host_nvs;

void host_nvs_reset(void)
{
    uint32_t seed = host_nvs.random_seed;
    memset(s_slots, 0, sizeof s_slots);
    host_nvs = (host_nvs_state_t){0};
    host_nvs.random_seed = seed;
}

static slot_t *find_slot(const char *key, int create)
{
    for (size_t i = 0; i < HOST_NVS_SLOTS; ++i)
        if (s_slots[i].used && strcmp(s_slots[i].key, key) == 0) return &s_slots[i];
    if (!create) return NULL;
    for (size_t i = 0; i < HOST_NVS_SLOTS; ++i)
        if (!s_slots[i].used) {
            memset(&s_slots[i], 0, sizeof s_slots[i]);
            s_slots[i].used = 1;
            snprintf(s_slots[i].key, sizeof s_slots[i].key, "%s", key);
            return &s_slots[i];
        }
    return NULL;
}

void host_nvs_put_u64(const char *key, uint64_t value)
{
    slot_t *s = find_slot(key, 1);
    if (!s) return;
    s->has = 1;
    s->committed = s->staged = value;
}

int host_nvs_has(const char *key)
{
    slot_t *s = find_slot(key, 0);
    return s && s->has;
}

void host_nvs_erase(const char *key)
{
    slot_t *s = find_slot(key, 0);
    if (s) memset(s, 0, sizeof *s);
}

esp_err_t nvs_open(const char *namespace_name, nvs_open_mode_t open_mode, nvs_handle_t *out_handle)
{
    (void)namespace_name;
    (void)open_mode;
    if (host_nvs.fail_open) return ESP_FAIL;
    if (out_handle) *out_handle = 1;
    return ESP_OK;
}

void nvs_close(nvs_handle_t handle) { (void)handle; }

esp_err_t nvs_get_u64(nvs_handle_t handle, const char *key, uint64_t *out_value)
{
    (void)handle;
    if (host_nvs.fail_get) return ESP_FAIL;
    slot_t *s = find_slot(key, 0);
    if (!s || !s->has) return ESP_ERR_NVS_NOT_FOUND;
    if (out_value) *out_value = s->committed;
    return ESP_OK;
}

esp_err_t nvs_set_u64(nvs_handle_t handle, const char *key, uint64_t value)
{
    (void)handle;
    if (host_nvs.fail_set) return ESP_FAIL;
    slot_t *s = find_slot(key, 1);
    if (!s) return ESP_FAIL;
    s->staged = value;
    return ESP_OK;
}

esp_err_t nvs_get_u32(nvs_handle_t handle, const char *key, uint32_t *out_value)
{
    uint64_t value = 0;
    esp_err_t e = nvs_get_u64(handle, key, &value);
    if (e == ESP_OK && out_value) *out_value = (uint32_t)value;
    return e;
}

esp_err_t nvs_set_u32(nvs_handle_t handle, const char *key, uint32_t value)
{
    return nvs_set_u64(handle, key, value);
}

esp_err_t nvs_commit(nvs_handle_t handle)
{
    (void)handle;
    if (host_nvs.fail_commit) return ESP_FAIL;
    for (size_t i = 0; i < HOST_NVS_SLOTS; ++i)
        if (s_slots[i].used) {
            s_slots[i].committed = s_slots[i].staged;
            s_slots[i].has = 1;
        }
    return ESP_OK;
}

void esp_fill_random(void *buf, size_t len)
{
    uint8_t *p = buf;
    uint32_t value = ++host_nvs.random_seed * 2654435761u + 0x9E3779B9u;
    for (size_t i = 0; i < len; ++i) p[i] = (uint8_t)(value >> ((i % 4) * 8));
}

uint32_t esp_random(void)
{
    uint32_t value = 0;
    esp_fill_random(&value, sizeof value);
    return value;
}
