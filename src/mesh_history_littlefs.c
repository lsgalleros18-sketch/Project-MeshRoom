#include "mesh_history.h"

#include "esp_littlefs.h"

#define LITTLEFS_PARTITION "littlefs"

static esp_err_t littlefs_mount(bool format_if_mount_failed)
{
    /* A fresh partition has no filesystem, and history is expendable, so a
     * corrupt one is reformatted rather than left unusable. */
    const esp_vfs_littlefs_conf_t conf = {
        .base_path = MESH_HISTORY_MOUNT,
        .partition_label = LITTLEFS_PARTITION,
        .format_if_mount_failed = format_if_mount_failed,
    };
    return esp_vfs_littlefs_register(&conf);
}

static esp_err_t littlefs_unmount(void)
{
    return esp_littlefs_mounted(LITTLEFS_PARTITION) ? esp_vfs_littlefs_unregister(LITTLEFS_PARTITION) : ESP_OK;
}

static bool littlefs_free_bytes(uint64_t *out)
{
    size_t total = 0, used = 0;
    if (!out || esp_littlefs_info(LITTLEFS_PARTITION, &total, &used) != ESP_OK || used > total) return false;
    *out = (uint64_t)(total - used);
    return true;
}

static const mesh_history_t s_littlefs = {
    .label = LITTLEFS_PARTITION,
    .mount = littlefs_mount,
    .unmount = littlefs_unmount,
    .free_bytes = littlefs_free_bytes,
};

const mesh_history_t *mesh_history_littlefs(void) { return &s_littlefs; }
