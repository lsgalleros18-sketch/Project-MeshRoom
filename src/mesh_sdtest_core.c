#include "mesh_sdtest_core.h"

static uint32_t xorshift32(uint32_t x)
{
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return x;
}

static uint8_t pattern_byte(uint32_t absolute, uint32_t seed)
{
    uint32_t block_offset = absolute % MESH_SDTEST_CHUNK;
    if (block_offset < 1024) {
        static const uint8_t values[] = {0x00, 0xff, 0xaa, 0x55};
        return values[block_offset / 256];
    }
    uint32_t word = absolute / 4;
    uint32_t value = xorshift32(seed ^ (word * 0x9e3779b9U));
    return (uint8_t)(value >> ((absolute % 4) * 8));
}

void mesh_sdtest_pattern(uint8_t *out, size_t length, uint32_t offset, uint32_t seed)
{
    if (!out) return;
    for (size_t i = 0; i < length; ++i) {
        uint32_t absolute = offset + (uint32_t)i;
        out[i] = pattern_byte(absolute, seed);
    }
}

bool mesh_sdtest_compare(const uint8_t *actual, size_t length, uint32_t offset,
                         uint32_t seed, size_t *first_mismatch, uint32_t *mismatch_count)
{
    if (!actual) return false;
    uint32_t mismatches = 0;
    size_t first = 0;
    for (size_t i = 0; i < length; ++i) if (pattern_byte(offset + (uint32_t)i, seed) != actual[i]) {
        if (!mismatches) first = i;
        ++mismatches;
    }
    if (first_mismatch) *first_mismatch = first;
    if (mismatch_count) *mismatch_count = mismatches;
    return mismatches == 0;
}

uint32_t mesh_sdtest_kbps(uint32_t bytes, uint32_t elapsed_ms)
{
    return elapsed_ms ? (uint32_t)(((uint64_t)bytes * 1000U) / (1024U * elapsed_ms)) : 0;
}

const char *mesh_sdtest_hint(mesh_sdtest_hint_t hint)
{
    switch (hint) {
    case MESH_SDTEST_HINT_NO_CARD: return "Likely: no card, poor contact, wiring, or power. Check the breakout documentation: some modules need 5 V at VCC; others are 3.3 V only.";
    case MESH_SDTEST_HINT_BAD_RESPONSE: return "Likely: MISO/MOSI swapped or shorted, unstable supply, or clock too fast for wiring; check connections and lower the configured SD clock.";
    case MESH_SDTEST_HINT_NO_FILESYSTEM: return "Likely: unsupported or missing FAT filesystem. The firmware never formats. Cards over 32 GB often use exFAT; format FAT32 on a PC. exFAT is disabled here.";
    case MESH_SDTEST_HINT_WRITE: return "Likely: card is full, write-protected/read-only, worn, or has unstable wiring/power.";
    case MESH_SDTEST_HINT_MISMATCH: return "Likely: unstable wiring or clock, or a failing card.";
    case MESH_SDTEST_HINT_OTHER: return "Likely: inspect the exact error and check card, wiring, module power, and filesystem.";
    default: return "";
    }
}
