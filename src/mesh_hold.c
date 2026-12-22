#include "mesh_hold.h"

#include <string.h>

void mesh_hold_init(mesh_hold_t *hold)
{
    if (hold) memset(hold, 0, sizeof *hold);
}

static void purge(mesh_hold_t *hold, uint32_t now_ms)
{
    for (unsigned i = 0; i < MESH_HOLD_SLOTS; ++i)
        if (hold->entries[i].used && (int32_t)(now_ms - hold->entries[i].deadline) >= 0)
            memset(&hold->entries[i], 0, sizeof hold->entries[i]);
}

bool mesh_hold_add(mesh_hold_t *hold, uint16_t node, uint32_t message_id,
                   const uint8_t *payload, size_t length, uint32_t now_ms)
{
    if (!hold || !payload || !length || length > MESH_V3_MAX_PAYLOAD || !node) return false;
    purge(hold, now_ms);
    int slot = -1;
    for (unsigned i = 0; i < MESH_HOLD_SLOTS; ++i) {
        if (hold->entries[i].used) continue;
        slot = (int)i;
        break;
    }
    if (slot < 0) {
        /* Full: the one closest to expiry has waited longest. */
        slot = 0;
        for (unsigned i = 1; i < MESH_HOLD_SLOTS; ++i)
            if ((int32_t)(hold->entries[i].deadline - hold->entries[slot].deadline) < 0) slot = (int)i;
    }
    mesh_hold_entry_t *e = &hold->entries[slot];
    memset(e, 0, sizeof *e);
    e->used = true;
    e->node = node;
    e->message_id = message_id;
    e->deadline = now_ms + MESH_HOLD_MS;
    e->length = (uint8_t)length;
    memcpy(e->payload, payload, length);
    return true;
}

bool mesh_hold_take(mesh_hold_t *hold, uint16_t node, uint32_t now_ms, uint8_t *payload,
                    size_t capacity, size_t *length, uint32_t *message_id)
{
    if (!hold || !payload || !length) return false;
    purge(hold, now_ms);
    for (unsigned i = 0; i < MESH_HOLD_SLOTS; ++i) {
        mesh_hold_entry_t *e = &hold->entries[i];
        if (!e->used || e->node != node) continue;
        if (e->length > capacity) return false;
        memcpy(payload, e->payload, e->length);
        *length = e->length;
        if (message_id) *message_id = e->message_id;
        memset(e, 0, sizeof *e);
        return true;
    }
    return false;
}
