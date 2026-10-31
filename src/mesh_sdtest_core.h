#ifndef MESH_SDTEST_CORE_H
#define MESH_SDTEST_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MESH_SDTEST_CHUNK 4096

typedef enum {
    MESH_SDTEST_HINT_NONE,
    MESH_SDTEST_HINT_NO_CARD,
    MESH_SDTEST_HINT_BAD_RESPONSE,
    MESH_SDTEST_HINT_NO_FILESYSTEM,
    MESH_SDTEST_HINT_WRITE,
    MESH_SDTEST_HINT_MISMATCH,
    MESH_SDTEST_HINT_OTHER
} mesh_sdtest_hint_t;

void mesh_sdtest_pattern(uint8_t *out, size_t length, uint32_t offset, uint32_t seed);
bool mesh_sdtest_compare(const uint8_t *actual, size_t length, uint32_t offset,
                         uint32_t seed, size_t *first_mismatch, uint32_t *mismatch_count);
uint32_t mesh_sdtest_kbps(uint32_t bytes, uint32_t elapsed_ms);
const char *mesh_sdtest_hint(mesh_sdtest_hint_t hint);

#endif
