/*
 * History storage backend. Records are plain files on a POSIX VFS, so a
 * backend only has to bring its filesystem up and report free space.
 */
#ifndef MESH_HISTORY_H
#define MESH_HISTORY_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifndef MESH_HISTORY_MOUNT
#define MESH_HISTORY_MOUNT "/littlefs"
#endif

typedef struct {
    const char *label;   /* partition label, for logs and unmount */
    esp_err_t (*mount)(bool format_if_mount_failed);
    esp_err_t (*unmount)(void);
    /* False when the filesystem cannot report free space. */
    bool (*free_bytes)(uint64_t *out);
} mesh_history_t;

const mesh_history_t *mesh_history_littlefs(void);

#endif
