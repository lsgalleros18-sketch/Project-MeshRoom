#include "mesh_outbox.h"

#include <string.h>

#define OUTBOX_MAGIC 0x42u   /* 'B' */
#define OUTBOX_VERSION 1u

void mesh_outbox_init(mesh_outbox_t *outbox)
{
    if (outbox) memset(outbox, 0, sizeof *outbox);
}

static void drop_first(mesh_outbox_t *outbox)
{
    if (MESH_OUTBOX_SLOTS < 2) {
        memset(&outbox->entries[0], 0, sizeof outbox->entries[0]);
        return;
    }
    memmove(&outbox->entries[0], &outbox->entries[1],
            (MESH_OUTBOX_SLOTS - 1) * sizeof outbox->entries[0]);
    memset(&outbox->entries[MESH_OUTBOX_SLOTS - 1], 0,
           sizeof outbox->entries[MESH_OUTBOX_SLOTS - 1]);
}

bool mesh_outbox_add(mesh_outbox_t *outbox, uint16_t node, const uint8_t *payload,
                     size_t length)
{
    if (!outbox || !payload || !length || length > MESH_V3_MAX_PAYLOAD ||
        node < 1 || node > 9999) return false;
    for (unsigned i = 0; i < MESH_OUTBOX_SLOTS; ++i) {
        mesh_outbox_entry_t *e = &outbox->entries[i];
        if (e->used && e->node == node && e->length == length &&
            memcmp(e->payload, payload, length) == 0) return true;
    }
    int slot = -1;
    for (unsigned i = 0; i < MESH_OUTBOX_SLOTS; ++i)
        if (!outbox->entries[i].used) { slot = (int)i; break; }
    if (slot < 0) { drop_first(outbox); slot = MESH_OUTBOX_SLOTS - 1; }
    mesh_outbox_entry_t *e = &outbox->entries[slot];
    memset(e, 0, sizeof *e);
    e->used = true;
    e->node = node;
    e->length = (uint8_t)length;
    memcpy(e->payload, payload, length);
    return true;
}

bool mesh_outbox_pop(mesh_outbox_t *outbox, uint16_t node, uint8_t *payload,
                     size_t capacity, size_t *length)
{
    if (!outbox || !payload || !length) return false;
    for (unsigned i = 0; i < MESH_OUTBOX_SLOTS; ++i) {
        mesh_outbox_entry_t *e = &outbox->entries[i];
        if (!e->used || e->node != node) continue;
        if (e->length > capacity) return false;
        memcpy(payload, e->payload, e->length);
        if (length) *length = e->length;
        memset(e, 0, sizeof *e);
        return true;
    }
    return false;
}

unsigned mesh_outbox_count(const mesh_outbox_t *outbox)
{
    unsigned count = 0;
    if (!outbox) return 0;
    for (unsigned i = 0; i < MESH_OUTBOX_SLOTS; ++i) count += outbox->entries[i].used ? 1u : 0u;
    return count;
}

size_t mesh_outbox_serialize(const mesh_outbox_t *outbox, uint8_t *out, size_t capacity)
{
    if (!outbox || !out || capacity < 3) return 0;
    size_t used = 0;
    out[used++] = OUTBOX_MAGIC;
    out[used++] = OUTBOX_VERSION;
    out[used++] = (uint8_t)mesh_outbox_count(outbox);
    for (unsigned i = 0; i < MESH_OUTBOX_SLOTS; ++i) {
        const mesh_outbox_entry_t *e = &outbox->entries[i];
        if (!e->used) continue;
        if (used + 4 + e->length > capacity) return 0;
        out[used++] = (uint8_t)(e->node & 0xFF);
        out[used++] = (uint8_t)(e->node >> 8);
        out[used++] = (uint8_t)(e->length & 0xFF);
        out[used++] = (uint8_t)(e->length >> 8);
        memcpy(out + used, e->payload, e->length);
        used += e->length;
    }
    return used;
}

bool mesh_outbox_load(mesh_outbox_t *outbox, const uint8_t *data, size_t length)
{
    if (!outbox || !data || length < 3) return false;
    if (data[0] != OUTBOX_MAGIC || data[1] != OUTBOX_VERSION) return false;
    mesh_outbox_init(outbox);
    unsigned expected = data[2];
    size_t p = 3;
    for (unsigned i = 0; i < expected; ++i) {
        if (p + 4 > length) { mesh_outbox_init(outbox); return false; }
        uint16_t node = (uint16_t)(data[p] | ((uint16_t)data[p + 1] << 8));
        size_t size = (size_t)(data[p + 2] | ((uint16_t)data[p + 3] << 8));
        p += 4;
        if (!size || size > MESH_V3_MAX_PAYLOAD || p + size > length) {
            mesh_outbox_init(outbox);
            return false;
        }
        if (!mesh_outbox_add(outbox, node, data + p, size)) {
            mesh_outbox_init(outbox);
            return false;
        }
        p += size;
    }
    return true;
}
