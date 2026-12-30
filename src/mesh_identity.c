#include "mesh_identity.h"

#include <stdio.h>
#include <string.h>

static bool expired(const mesh_identity_entry_t *e, uint32_t now_ms)
{
    return (uint32_t)(now_ms - e->seen_ms) > MESH_IDENTITY_TTL_MS;
}

void mesh_identity_init(mesh_identity_table_t *table)
{
    if (table) memset(table, 0, sizeof *table);
}

bool mesh_identity_observe(mesh_identity_table_t *table, uint16_t node,
                           const char *user, size_t length, bool verified,
                           uint32_t now_ms)
{
    if (!table || !user || node < 1 || node > 9999 || !length ||
        length > MESH_V3_MAX_TO_BYTES) return false;
    mesh_identity_entry_t *slot = NULL;
    for (unsigned i = 0; i < MESH_IDENTITY_LIMIT; ++i) {
        mesh_identity_entry_t *e = &table->entries[i];
        if (e->used && e->node == node && strlen(e->user) == length &&
            memcmp(e->user, user, length) == 0) {
            /* A failed/unverified record must not remove verified status. */
            if (e->verified && !verified) return false;
            slot = e;
            break;
        }
        if (!slot && (!e->used || expired(e, now_ms))) slot = e;
    }
    if (!slot) {
        /* Full of live bindings: replace the least recently heard one. */
        for (unsigned i = 0; i < MESH_IDENTITY_LIMIT; ++i)
            if (!slot || (int32_t)(table->entries[i].seen_ms - slot->seen_ms) < 0)
                slot = &table->entries[i];
    }
    if (!slot) return false;
    memset(slot, 0, sizeof *slot);
    slot->used = true;
    /* A later unsigned announcement drops the verification: the claim is only
     * as good as the newest record for it. */
    slot->verified = verified;
    slot->node = node;
    memcpy(slot->user, user, length);
    slot->user[length] = 0;
    slot->seen_ms = now_ms;
    return true;
}

bool mesh_identity_node(const mesh_identity_table_t *table, const char *user,
                        uint16_t node, uint32_t now_ms)
{
    if (!table || !user || !*user || !node) return false;
    for (unsigned i = 0; i < MESH_IDENTITY_LIMIT; ++i) {
        const mesh_identity_entry_t *e = &table->entries[i];
        if (!e->used || !e->verified || expired(e, now_ms)) continue;
        if (e->node == node && strcmp(e->user, user) == 0) return true;
    }
    return false;
}

size_t mesh_identity_accounts(const mesh_identity_table_t *table, uint32_t now_ms,
                              mesh_identity_account_t *out, size_t capacity)
{
    if (!table || !out || !capacity) return 0;
    size_t count = 0;
    for (unsigned i = 0; i < MESH_IDENTITY_LIMIT && count < capacity; ++i) {
        const mesh_identity_entry_t *e = &table->entries[i];
        if (!e->used || !e->verified || expired(e, now_ms)) continue;
        mesh_identity_account_t *row = &out[count++];
        row->node = e->node;
        snprintf(row->user, sizeof row->user, "%s", e->user);
    }
    return count;
}

bool mesh_identity_user(const mesh_identity_table_t *table, uint16_t node,
                        uint32_t now_ms, bool *verified, char *out, size_t capacity)
{
    if (!table || !out || !capacity) return false;
    const mesh_identity_entry_t *newest = NULL;
    for (unsigned i = 0; i < MESH_IDENTITY_LIMIT; ++i) {
        const mesh_identity_entry_t *e = &table->entries[i];
        if (!e->used || e->node != node || expired(e, now_ms)) continue;
        if (!newest || (int32_t)(e->seen_ms - newest->seen_ms) > 0) newest = e;
    }
    if (!newest) return false;
    if (verified) *verified = newest->verified;
    snprintf(out, capacity, "%s", newest->user);
    return true;
}
