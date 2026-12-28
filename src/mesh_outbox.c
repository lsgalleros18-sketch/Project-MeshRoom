#include "mesh_outbox.h"

#include <string.h>

#define OUTBOX_MAGIC 0x42u   /* 'B' */
#define OUTBOX_VERSION 4u   /* 3 -> 4: entries carry their accrued queue age */
#define OUTBOX_ENTRY_V3 9u
#define OUTBOX_ENTRY_V4 13u

/* Age includes the current run, and stops at the stale mark: past that only "it
 * is old" matters, and an unbounded sum could wrap. */
static uint32_t entry_age(const mesh_outbox_entry_t *e, uint32_t now_ms)
{
    /* Uptime only moves forward within a run and load re-stamps the entry, so
     * the difference needs no sign check; the sum saturates well before wrap. */
    uint64_t age = (uint64_t)e->age_ms + (uint32_t)(now_ms - e->stamp_ms);
    return age > MESH_OUTBOX_STALE_MS ? MESH_OUTBOX_STALE_MS : (uint32_t)age;
}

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

bool mesh_outbox_add_id(mesh_outbox_t *outbox, uint16_t node, uint32_t message_id,
                        const uint8_t *payload, size_t length, uint32_t now_ms)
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
    e->message_id = message_id;
    e->stamp_ms = now_ms;
    e->length = (uint8_t)length;
    memcpy(e->payload, payload, length);
    return true;
}

bool mesh_outbox_take(const mesh_outbox_t *outbox, uint16_t node, uint32_t now_ms,
                      uint8_t *payload, size_t capacity, size_t *length,
                      uint32_t *message_id)
{
    if (!outbox || !payload || !length) return false;
    for (unsigned i = 0; i < MESH_OUTBOX_SLOTS; ++i) {
        const mesh_outbox_entry_t *e = &outbox->entries[i];
        if (!e->used || e->node != node) continue;
        if (e->attempts >= MESH_OUTBOX_MAX_REPLAYS) continue;
        if (e->retry_at_ms && (int32_t)(now_ms - e->retry_at_ms) < 0) continue;
        if (e->length > capacity) return false;
        memcpy(payload, e->payload, e->length);
        *length = e->length;
        if (message_id) *message_id = e->message_id;
        return true;
    }
    return false;
}

bool mesh_outbox_hold(mesh_outbox_t *outbox, uint16_t node, uint32_t message_id,
                      uint32_t until_ms)
{
    if (!outbox) return false;
    for (unsigned i = 0; i < MESH_OUTBOX_SLOTS; ++i) {
        mesh_outbox_entry_t *e = &outbox->entries[i];
        if (!e->used || e->node != node) continue;
        if (message_id && e->message_id != message_id) continue;
        e->retry_at_ms = until_ms;
        return true;
    }
    return false;
}

bool mesh_outbox_backoff(mesh_outbox_t *outbox, uint16_t node, uint32_t message_id,
                         uint32_t now_ms)
{
    if (!outbox) return false;
    for (unsigned i = 0; i < MESH_OUTBOX_SLOTS; ++i) {
        mesh_outbox_entry_t *e = &outbox->entries[i];
        if (!e->used || e->node != node) continue;
        if (message_id && e->message_id != message_id) continue;
        if (++e->attempts >= MESH_OUTBOX_MAX_REPLAYS) {
            memset(e, 0, sizeof *e);
            return true;
        }
        uint32_t delay = MESH_OUTBOX_BACKOFF_MS << (e->attempts - 1);
        if (delay > MESH_OUTBOX_BACKOFF_MAX_MS) delay = MESH_OUTBOX_BACKOFF_MAX_MS;
        e->retry_at_ms = now_ms + delay;
        return false;
    }
    return false;
}

bool mesh_outbox_drop(mesh_outbox_t *outbox, uint16_t node, uint32_t message_id)
{
    if (!outbox || !message_id) return false;
    for (unsigned i = 0; i < MESH_OUTBOX_SLOTS; ++i) {
        mesh_outbox_entry_t *e = &outbox->entries[i];
        if (!e->used || e->node != node || e->message_id != message_id) continue;
        memset(e, 0, sizeof *e);
        return true;
    }
    return false;
}

size_t mesh_outbox_snapshot(const mesh_outbox_t *outbox, mesh_outbox_entry_t *out,
                            size_t capacity)
{
    if (!outbox || !out || !capacity) return 0;
    size_t count = 0;
    for (unsigned i = 0; i < MESH_OUTBOX_SLOTS && count < capacity; ++i)
        if (outbox->entries[i].used) out[count++] = outbox->entries[i];
    return count;
}

unsigned mesh_outbox_count(const mesh_outbox_t *outbox)
{
    unsigned count = 0;
    if (!outbox) return 0;
    for (unsigned i = 0; i < MESH_OUTBOX_SLOTS; ++i) count += outbox->entries[i].used ? 1u : 0u;
    return count;
}

bool mesh_outbox_age_refresh(mesh_outbox_t *outbox, uint32_t now_ms)
{
    if (!outbox) return false;
    bool changed = false;
    for (unsigned i = 0; i < MESH_OUTBOX_SLOTS; ++i) {
        mesh_outbox_entry_t *e = &outbox->entries[i];
        if (!e->used || now_ms - e->stamp_ms < MESH_OUTBOX_AGE_SAVE_MS) continue;
        e->age_ms = entry_age(e, now_ms);
        e->stamp_ms = now_ms;
        changed = true;
    }
    return changed;
}

unsigned mesh_outbox_stale(const mesh_outbox_t *outbox, uint32_t now_ms,
                           uint32_t *oldest_ms)
{
    unsigned stale = 0;
    uint32_t oldest = 0;
    if (!outbox) {
        if (oldest_ms) *oldest_ms = 0;
        return 0;
    }
    for (unsigned i = 0; i < MESH_OUTBOX_SLOTS; ++i) {
        const mesh_outbox_entry_t *e = &outbox->entries[i];
        if (!e->used) continue;
        uint32_t age = entry_age(e, now_ms);
        if (age < MESH_OUTBOX_STALE_MS) continue;
        ++stale;
        if (age > oldest) oldest = age;
    }
    if (oldest_ms) *oldest_ms = oldest;
    return stale;
}

size_t mesh_outbox_serialize(const mesh_outbox_t *outbox, uint8_t *out, size_t capacity,
                             uint32_t now_ms)
{
    if (!outbox || !out || capacity < 3) return 0;
    size_t used = 0;
    out[used++] = OUTBOX_MAGIC;
    out[used++] = OUTBOX_VERSION;
    out[used++] = (uint8_t)mesh_outbox_count(outbox);
    for (unsigned i = 0; i < MESH_OUTBOX_SLOTS; ++i) {
        const mesh_outbox_entry_t *e = &outbox->entries[i];
        if (!e->used) continue;
        if (used + OUTBOX_ENTRY_V4 + e->length > capacity) return 0;
        out[used++] = (uint8_t)(e->node & 0xFF);
        out[used++] = (uint8_t)(e->node >> 8);
        out[used++] = (uint8_t)(e->message_id & 0xFF);
        out[used++] = (uint8_t)((e->message_id >> 8) & 0xFF);
        out[used++] = (uint8_t)((e->message_id >> 16) & 0xFF);
        out[used++] = (uint8_t)((e->message_id >> 24) & 0xFF);
        out[used++] = e->attempts;
        out[used++] = (uint8_t)(e->length & 0xFF);
        out[used++] = (uint8_t)(e->length >> 8);
        uint32_t age = entry_age(e, now_ms);
        out[used++] = (uint8_t)(age & 0xFF);
        out[used++] = (uint8_t)((age >> 8) & 0xFF);
        out[used++] = (uint8_t)((age >> 16) & 0xFF);
        out[used++] = (uint8_t)((age >> 24) & 0xFF);
        memcpy(out + used, e->payload, e->length);
        used += e->length;
    }
    return used;
}

bool mesh_outbox_load(mesh_outbox_t *outbox, const uint8_t *data, size_t length,
                      uint32_t now_ms)
{
    if (!outbox || !data || length < 3) return false;
    if (data[0] != OUTBOX_MAGIC) return false;
    /* v3 blobs load too: discarding them would lose queued mail on upgrade. */
    if (data[1] != OUTBOX_VERSION && data[1] != 3u) return false;
    size_t entry_size = data[1] == 3u ? OUTBOX_ENTRY_V3 : OUTBOX_ENTRY_V4;
    mesh_outbox_init(outbox);
    unsigned expected = data[2];
    size_t p = 3;
    for (unsigned i = 0; i < expected; ++i) {
        if (p + entry_size > length) { mesh_outbox_init(outbox); return false; }
        uint16_t node = (uint16_t)(data[p] | ((uint16_t)data[p + 1] << 8));
        uint32_t message_id = (uint32_t)data[p + 2] | ((uint32_t)data[p + 3] << 8) |
                              ((uint32_t)data[p + 4] << 16) | ((uint32_t)data[p + 5] << 24);
        uint8_t attempts = data[p + 6];
        size_t size = (size_t)(data[p + 7] | ((uint16_t)data[p + 8] << 8));
        uint32_t age = entry_size == OUTBOX_ENTRY_V4
                            ? (uint32_t)data[p + 9] | ((uint32_t)data[p + 10] << 8) |
                                  ((uint32_t)data[p + 11] << 16) | ((uint32_t)data[p + 12] << 24)
                            : 0;
        p += entry_size;
        if (!size || size > MESH_V3_MAX_PAYLOAD || p + size > length) {
            mesh_outbox_init(outbox);
            return false;
        }
        unsigned before = mesh_outbox_count(outbox);
        if (!mesh_outbox_add_id(outbox, node, message_id, data + p, size, now_ms)) {
            mesh_outbox_init(outbox);
            return false;
        }
        /* The saved deadline was uptime, so a reboot re-arms it. The replay count
         * and the accrued age survive, so the budget still ends and the entry
         * still becomes visibly old. A duplicate adds nothing and keeps the age
         * of the entry already held. */
        if (mesh_outbox_count(outbox) > before) {
            /* Find the entry just added: the count is not its slot index when
             * the queue is not packed from zero, so the old count-1 lookup
             * could stamp a different entry. */
            for (unsigned j = 0; j < MESH_OUTBOX_SLOTS; ++j) {
                mesh_outbox_entry_t *e = &outbox->entries[j];
                if (!e->used || e->node != node || e->message_id != message_id ||
                    e->length != size || memcmp(e->payload, data + p, size) != 0) continue;
                e->attempts = attempts;
                e->age_ms = age;
                break;
            }
        }
        p += size;
    }
    return true;
}
