/* Sealed envelopes that arrived before their sender's identity record: kept for
 * a moment, retried once the key is pinned, dropped when the timer runs out. */
#ifndef MESH_HOLD_H
#define MESH_HOLD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mesh_protocol.h"

#define MESH_HOLD_SLOTS 2
#define MESH_HOLD_MS 30000u

typedef struct {
    bool used;
    uint16_t node;
    uint32_t message_id;
    uint32_t deadline;
    uint8_t length;
    uint8_t payload[MESH_V3_MAX_PAYLOAD];
} mesh_hold_entry_t;

typedef struct {
    mesh_hold_entry_t entries[MESH_HOLD_SLOTS];
} mesh_hold_t;

void mesh_hold_init(mesh_hold_t *hold);

/* Holds one payload. Expired entries are dropped first; when no slot is free
 * the entry that has waited longest makes way. False if the payload cannot be
 * held at all. */
bool mesh_hold_add(mesh_hold_t *hold, uint16_t node, uint32_t message_id,
                   const uint8_t *payload, size_t length, uint32_t now_ms);

/* Removes and returns the oldest live entry for this node. */
bool mesh_hold_take(mesh_hold_t *hold, uint16_t node, uint32_t now_ms, uint8_t *payload,
                    size_t capacity, size_t *length, uint32_t *message_id);

#endif
