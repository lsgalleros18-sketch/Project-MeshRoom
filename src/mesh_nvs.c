#include "mesh_nvs.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "mesh_auth.h"
#include "nvs.h"

typedef enum { VALUE_U8, VALUE_U32, VALUE_U64, VALUE_I64, VALUE_STR, VALUE_BLOB } value_type_t;

static bool target_has_key(nvs_handle_t handle, const char *key, value_type_t type, esp_err_t *result)
{
    uint8_t u8;
    uint32_t u32;
    uint64_t u64;
    int64_t i64;
    size_t size = 0;
    switch (type) {
    case VALUE_U8: *result = nvs_get_u8(handle, key, &u8); break;
    case VALUE_U32: *result = nvs_get_u32(handle, key, &u32); break;
    case VALUE_U64: *result = nvs_get_u64(handle, key, &u64); break;
    case VALUE_I64: *result = nvs_get_i64(handle, key, &i64); break;
    case VALUE_STR: *result = nvs_get_str(handle, key, NULL, &size); break;
    case VALUE_BLOB: *result = nvs_get_blob(handle, key, NULL, &size); break;
    default: *result = ESP_ERR_INVALID_ARG; break;
    }
    return *result == ESP_OK;
}

static esp_err_t move_key(nvs_handle_t from, nvs_handle_t to, const char *key, value_type_t type)
{
    esp_err_t e;
    uint8_t u8;
    uint32_t u32;
    uint64_t u64;
    int64_t i64;
    size_t size = 0;
    void *buffer = NULL;

    if (target_has_key(to, key, type, &e)) {
        e = nvs_erase_key(from, key);
        return e == ESP_OK ? nvs_commit(from) :
               e == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : e;
    }
    if (e != ESP_ERR_NVS_NOT_FOUND) return e;

    switch (type) {
    case VALUE_U8:
        e = nvs_get_u8(from, key, &u8);
        if (e == ESP_OK) e = nvs_set_u8(to, key, u8);
        break;
    case VALUE_U32:
        e = nvs_get_u32(from, key, &u32);
        if (e == ESP_OK) e = nvs_set_u32(to, key, u32);
        break;
    case VALUE_U64:
        e = nvs_get_u64(from, key, &u64);
        if (e == ESP_OK) e = nvs_set_u64(to, key, u64);
        break;
    case VALUE_I64:
        e = nvs_get_i64(from, key, &i64);
        if (e == ESP_OK) e = nvs_set_i64(to, key, i64);
        break;
    case VALUE_STR:
        e = nvs_get_str(from, key, NULL, &size);
        if (e == ESP_OK && (buffer = malloc(size)) == NULL) e = ESP_ERR_NO_MEM;
        if (e == ESP_OK) e = nvs_get_str(from, key, buffer, &size);
        if (e == ESP_OK) e = nvs_set_str(to, key, buffer);
        break;
    case VALUE_BLOB:
        e = nvs_get_blob(from, key, NULL, &size);
        if (e == ESP_OK && (buffer = malloc(size)) == NULL) e = ESP_ERR_NO_MEM;
        if (e == ESP_OK) e = nvs_get_blob(from, key, buffer, &size);
        if (e == ESP_OK) e = nvs_set_blob(to, key, buffer, size);
        break;
    default:
        return ESP_ERR_INVALID_ARG;
    }
    free(buffer);
    if (e == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (e != ESP_OK) return e;
    e = nvs_commit(to);
    if (e != ESP_OK) return e;
    e = nvs_erase_key(from, key);
    return e == ESP_OK ? nvs_commit(from) : e;
}

static esp_err_t move_group(const char *destination, const char *const *keys,
                            const value_type_t *types, size_t count)
{
    nvs_handle_t from = 0, to = 0;
    esp_err_t e = nvs_open("meshroom", NVS_READWRITE, &from);
    if (e == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (e != ESP_OK) return e;
    e = nvs_open(destination, NVS_READWRITE, &to);
    if (e == ESP_OK) {
        for (size_t i = 0; i < count && e == ESP_OK; ++i)
            e = move_key(from, to, keys[i], types[i]);
    }
    if (to) nvs_close(to);
    if (from) nvs_close(from);
    return e;
}

esp_err_t mesh_nvs_migrate(void)
{
    static const char *const config_keys[] = {
        "setup_complete", "node_id", "display_name", "radio_freq", "radio_power", "time_offset"
    };
    static const value_type_t config_types[] = {
        VALUE_U8, VALUE_STR, VALUE_STR, VALUE_U32, VALUE_U8, VALUE_I64
    };
    static const char *const security_keys[] = {"mesh_key", "id_priv", "seq_next", "nonce_next"};
    static const value_type_t security_types[] = {VALUE_BLOB, VALUE_BLOB, VALUE_U64, VALUE_U64};
    static const char *const queue_keys[] = {"outbox", "mailbox"};
    static const value_type_t queue_types[] = {VALUE_BLOB, VALUE_BLOB};
    static const char *const auth_shared_keys[] = {"session_cap", "self_reg"};
    static const value_type_t auth_shared_types[] = {VALUE_U8, VALUE_U8};
    esp_err_t e = move_group(MESH_NVS_CONFIG, config_keys, config_types,
                             sizeof(config_keys) / sizeof(config_keys[0]));
    if (e == ESP_OK) e = move_group(MESH_NVS_SECURITY, security_keys, security_types,
                                    sizeof(security_keys) / sizeof(security_keys[0]));
    if (e == ESP_OK) e = move_group(MESH_NVS_QUEUES, queue_keys, queue_types,
                                    sizeof(queue_keys) / sizeof(queue_keys[0]));
    if (e == ESP_OK) e = move_group(MESH_NVS_AUTH, auth_shared_keys, auth_shared_types,
                                    sizeof(auth_shared_keys) / sizeof(auth_shared_keys[0]));
    if (e != ESP_OK) return e;

    static const char suffix[] = "nsvade";
    char key[16];
    for (unsigned user = 0; user < MESH_AUTH_MAX_USERS; ++user) {
        for (size_t i = 0; i < sizeof(suffix) - 1; ++i) {
            snprintf(key, sizeof key, "u%u_%c", user, suffix[i]);
            value_type_t type = suffix[i] == 'n' || suffix[i] == 'd' ? VALUE_STR :
                                suffix[i] == 's' || suffix[i] == 'v' ? VALUE_BLOB : VALUE_U8;
            e = move_group(MESH_NVS_AUTH, (const char *const[]){key}, &type, 1);
            if (e != ESP_OK) return e;
        }
    }
    return ESP_OK;
}
