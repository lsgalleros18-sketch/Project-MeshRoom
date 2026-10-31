#include "mesh_manager.h"

#include <string.h>

static uint32_t mesh_next_message_id(mesh_manager_t *manager)
{
    for (size_t attempt = 0; attempt <= (size_t)MESH_PENDING_CAPACITY; ++attempt) {
        if (++manager->next_id == 0) manager->next_id = 1;
        bool used = false;
        for (size_t i = 0; i < (size_t)MESH_PENDING_CAPACITY; ++i)
            if (manager->pending[i].state != MESH_SLOT_FREE && manager->pending[i].message_id == manager->next_id) used = true;
        if (!used) return manager->next_id;
    }
    return 0;
}

void mesh_manager_init(mesh_manager_t *manager, uint32_t seed)
{
    if (!manager) return;
    memset(manager, 0, sizeof(*manager));
    manager->next_id = seed ? seed : 1;
}

uint32_t mesh_manager_broadcast_id(mesh_manager_t *manager)
{
    return manager ? mesh_next_message_id(manager) : 0;
}

int mesh_manager_reserve(mesh_manager_t *manager, const char *source, const char *destination,
                         const uint8_t *payload, size_t length, uint32_t *id)
{
    if (!manager || !source || !destination || !payload || !id || length == 0 || length > (size_t)MESH_MAX_PAYLOAD ||
        !mesh_node_id_valid(source) || mesh_node_id_is_broadcast(source) ||
        !mesh_node_id_valid(destination) || mesh_node_id_is_broadcast(destination)) return -1;
    size_t slot = MESH_PENDING_CAPACITY;
    for (size_t i = 0; i < (size_t)MESH_PENDING_CAPACITY; ++i) if (manager->pending[i].state == MESH_SLOT_FREE) { slot = i; break; }
    if (slot == (size_t)MESH_PENDING_CAPACITY) return -2;
    uint32_t candidate = mesh_next_message_id(manager);
    if (!candidate) return -1;
    mesh_pending_entry_t *entry = &manager->pending[slot];
    memset(entry, 0, sizeof(*entry)); entry->state = MESH_SLOT_RESERVED; entry->message_id = candidate;
    memcpy(entry->source, source, strlen(source) + 1);
    memcpy(entry->destination, destination, strlen(destination) + 1);
    memcpy(entry->payload, payload, length); entry->payload_length = (uint8_t)length;
    *id = candidate;
    return (int)slot;
}

void mesh_manager_commit(mesh_manager_t *manager, size_t slot)
{
    if (manager && slot < (size_t)MESH_PENDING_CAPACITY && manager->pending[slot].state == MESH_SLOT_RESERVED) manager->pending[slot].state = MESH_SLOT_QUEUED;
}

void mesh_manager_release(mesh_manager_t *manager, size_t slot)
{
    if (manager && slot < (size_t)MESH_PENDING_CAPACITY) memset(&manager->pending[slot], 0, sizeof(manager->pending[slot]));
}

void mesh_manager_tx_done(mesh_manager_t *manager, uint32_t id, uint64_t timestamp_ms)
{
    if (!manager) return;
    for (size_t i = 0; i < (size_t)MESH_PENDING_CAPACITY; ++i)
        if (manager->pending[i].state == MESH_SLOT_QUEUED && manager->pending[i].message_id == id) {
            manager->pending[i].state = MESH_SLOT_PENDING; manager->pending[i].tx_done_timestamp_ms = timestamp_ms; return;
        }
}

void mesh_manager_tx_failed(mesh_manager_t *manager, uint32_t id)
{
    if (!manager) return;
    for (size_t i = 0; i < (size_t)MESH_PENDING_CAPACITY; ++i)
        if (manager->pending[i].state == MESH_SLOT_QUEUED && manager->pending[i].message_id == id) { mesh_manager_release(manager, i); return; }
}

bool mesh_manager_ack(mesh_manager_t *manager, const char *local_id, const mesh_packet_t *ack, uint32_t *local_handle)
{
    if (!manager || !local_id || !ack || ack->type != MESH_TYPE_ACK) return false;
    for (size_t i = 0; i < (size_t)MESH_PENDING_CAPACITY; ++i) {
        mesh_pending_entry_t *entry = &manager->pending[i];
        if (entry->state == MESH_SLOT_PENDING && entry->message_id == ack->message_id &&
            mesh_node_id_equal(entry->destination, ack->source) &&
            mesh_node_id_equal(entry->source, ack->destination) && mesh_node_id_equal(local_id, ack->destination)) {
            entry->state = MESH_SLOT_DELIVERED; if(local_handle)*local_handle=entry->local_handle;mesh_manager_release(manager, i); return true;
        }
    }
    return false;
}

bool mesh_duplicate_seen(const mesh_duplicate_cache_t *cache, const char *source, uint32_t id)
{
    if (!cache || !source) return false;
    for (size_t i = 0; i < (size_t)MESH_DUPLICATE_CAPACITY; ++i)
        if (cache->entries[i].occupied && cache->entries[i].message_id == id &&
            mesh_node_id_equal(cache->entries[i].source, source)) return true;
    return false;
}

mesh_duplicate_decision_t mesh_duplicate_decide(const mesh_duplicate_cache_t *cache,
                                                const char *source, uint32_t id, bool broadcast)
{
    bool duplicate = mesh_duplicate_seen(cache, source, id);
    return (mesh_duplicate_decision_t){
        .deliver = !duplicate,
        .acknowledge = !broadcast,
        .duplicate = duplicate
    };
}

void mesh_duplicate_add(mesh_duplicate_cache_t *cache, const char *source, uint32_t id)
{
    if (!cache || !source || !mesh_node_id_valid(source) || mesh_node_id_is_broadcast(source)) return;
    mesh_duplicate_entry_t *entry = &cache->entries[cache->next++ % MESH_DUPLICATE_CAPACITY];
    memcpy(entry->source, source, strlen(source) + 1); entry->message_id = id; entry->occupied = true;
}

mesh_tx_kind_t mesh_tx_select(bool data_waiting, bool ack_waiting, uint8_t completed_acks)
{
    if (ack_waiting && (!data_waiting || completed_acks < MESH_ACK_PRIORITY_BURST)) return MESH_TX_ACK;
    if (data_waiting) return MESH_TX_DATA;
    return MESH_TX_NONE;
}

uint8_t mesh_tx_attempt_completed(mesh_tx_kind_t kind, uint8_t completed_acks)
{
    if (kind == MESH_TX_DATA) return 0;
    if (kind == MESH_TX_ACK && completed_acks < UINT8_MAX) return (uint8_t)(completed_acks + 1);
    return completed_acks;
}
