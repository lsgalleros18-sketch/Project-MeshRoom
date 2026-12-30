/* Host stand-in for the ESP-IDF NVS header, for persistence modules. */
#ifndef MESH_HOST_NVS_H
#define MESH_HOST_NVS_H

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

typedef uint32_t nvs_handle_t;
typedef enum { NVS_READONLY = 0, NVS_READWRITE = 1 } nvs_open_mode_t;
typedef enum { NVS_TYPE_U8 = 1, NVS_TYPE_U32 = 2, NVS_TYPE_U64 = 3, NVS_TYPE_BLOB = 4, NVS_TYPE_ANY = 0xFF } nvs_type_t;

typedef struct {
    int fail_open, fail_get, fail_set, fail_commit;
    uint32_t random_seed;
} host_nvs_state_t;
extern host_nvs_state_t host_nvs;

void host_nvs_reset(void);
void host_nvs_put_u64(const char *key, uint64_t value);
int host_nvs_has(const char *key);
void host_nvs_erase(const char *key);

esp_err_t nvs_open(const char *namespace_name, nvs_open_mode_t open_mode, nvs_handle_t *out_handle);
void nvs_close(nvs_handle_t handle);
esp_err_t nvs_get_u64(nvs_handle_t handle, const char *key, uint64_t *out_value);
esp_err_t nvs_set_u64(nvs_handle_t handle, const char *key, uint64_t value);
esp_err_t nvs_get_u32(nvs_handle_t handle, const char *key, uint32_t *out_value);
esp_err_t nvs_set_u32(nvs_handle_t handle, const char *key, uint32_t value);
esp_err_t nvs_commit(nvs_handle_t handle);

#endif
