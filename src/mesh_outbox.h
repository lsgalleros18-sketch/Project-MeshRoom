/*
 * DMs that never got an ACK, held for a retry when the destination is heard.
 *
 * Entries keep the already-encoded v3 payload, so a sealed DM stays sealed and a
 * plaintext one needs no re-encoding. Persisted as one NVS blob, four slots,
 * oldest dropped first.
 *
 * shortcut: the retry is fire-and-forget (no ACK tracking, no new history
 * record), so the sender keeps the original "Failed" status even when the
 * message later arrives; upgrade when the manager can park a slot after the last
 * attempt instead of releasing it.
 */
#ifndef MESH_OUTBOX_H
#define MESH_OUTBOX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mesh_protocol.h"

#define MESH_OUTBOX_SLOTS 4
#define MESH_OUTBOX_BLOB_MAX (2 + MESH_OUTBOX_SLOTS * (4 + MESH_V3_MAX_PAYLOAD))

typedef struct {
    bool used;
    uint16_t node;
    uint8_t length;
    uint8_t payload[MESH_V3_MAX_PAYLOAD];
} mesh_outbox_entry_t;

typedef struct {
    mesh_outbox_entry_t entries[MESH_OUTBOX_SLOTS];
} mesh_outbox_t;

void mesh_outbox_init(mesh_outbox_t *outbox);

/* Queues one payload. A repeat of the same node and bytes is ignored; a full
 * queue drops its oldest entry to make room. */
bool mesh_outbox_add(mesh_outbox_t *outbox, uint16_t node, const uint8_t *payload,
                     size_t length);

/* Takes the oldest entry for this node, removing it. False when it has none. */
bool mesh_outbox_pop(mesh_outbox_t *outbox, uint16_t node, uint8_t *payload,
                     size_t capacity, size_t *length);

unsigned mesh_outbox_count(const mesh_outbox_t *outbox);

size_t mesh_outbox_serialize(const mesh_outbox_t *outbox, uint8_t *out, size_t capacity);
bool mesh_outbox_load(mesh_outbox_t *outbox, const uint8_t *data, size_t length);

#endif
