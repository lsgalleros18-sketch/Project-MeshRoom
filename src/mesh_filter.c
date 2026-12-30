#include "mesh_filter.h"

static bool dedup_expired(uint32_t seen_ms, uint32_t now_ms)
{
    return (uint32_t)(now_ms - seen_ms) >= MESH_DEDUP_EXPIRY_MS;
}

void mesh_dedup_init(mesh_dedup_cache_t *cache, mesh_dedup_entry_t *entries,
                     size_t capacity)
{
    if (cache == NULL)
    {
        return;
    }
    cache->entries = entries;
    cache->capacity = (entries == NULL) ? 0 : capacity;
    cache->next = 0;
    if (entries == NULL)
    {
        return;
    }
    for (size_t i = 0; i < capacity; i++)
    {
        entries[i].origin_node = 0;
        entries[i].origin_seq = 0;
        entries[i].seen_ms = 0;
    }
}

bool mesh_dedup_observe(mesh_dedup_cache_t *cache, uint16_t origin_node,
                        uint64_t origin_seq, uint32_t now_ms)
{
    /* An invalid node never reaches here from a parsed frame; do not let it
     * occupy a slot or a duplicate would be re-accepted without a record. */
    if (cache == NULL || cache->entries == NULL || cache->capacity == 0
        || origin_node == 0)
    {
        return true;
    }
    size_t slot = cache->capacity;
    for (size_t i = 0; i < cache->capacity; i++)
    {
        const mesh_dedup_entry_t *entry = &cache->entries[i];
        if (entry->origin_node == 0 || dedup_expired(entry->seen_ms, now_ms))
        {
            if (slot == cache->capacity)
            {
                slot = i;
            }
            continue;
        }
        if (entry->origin_node == origin_node && entry->origin_seq == origin_seq)
        {
            return false;
        }
    }
    if (slot == cache->capacity)
    {
        /* Full of live entries: overwrite round robin so the cache stays
         * bounded instead of dropping the packet unrecorded. */
        slot = cache->next;
        cache->next = (cache->next + 1) % cache->capacity;
    }
    cache->entries[slot].origin_node = origin_node;
    cache->entries[slot].origin_seq = origin_seq;
    cache->entries[slot].seen_ms = now_ms;
    return true;
}

static mesh_replay_window_t *replay_window(mesh_replay_table_t *table,
                                           uint16_t tx_node, uint32_t nonce_prefix)
{
    for (size_t i = 0; i < MESH_NODE_LIMIT; i++)
    {
        if (table->windows[i].tx_node == tx_node &&
            table->windows[i].nonce_prefix == nonce_prefix)
        {
            return &table->windows[i];
        }
    }
    mesh_replay_window_t *window = &table->windows[table->next];
    table->next = (table->next + 1) % MESH_NODE_LIMIT;
    window->tx_node = tx_node;
    window->nonce_prefix = nonce_prefix;
    window->highest = 0;
    window->seen = 0;
    return window;
}

void mesh_replay_init(mesh_replay_table_t *table)
{
    if (table == NULL)
    {
        return;
    }
    for (size_t i = 0; i < MESH_NODE_LIMIT; i++)
    {
        table->windows[i].tx_node = 0;
        table->windows[i].nonce_prefix = 0;
        table->windows[i].highest = 0;
        table->windows[i].seen = 0;
    }
    table->next = 0;
}

mesh_replay_result_t mesh_replay_observe(mesh_replay_table_t *table,
                                         uint16_t tx_node, uint32_t nonce_prefix,
                                         uint64_t counter)
{
    if (table == NULL || tx_node == 0)
    {
        return MESH_REPLAY_STALE;
    }
    mesh_replay_window_t *window = replay_window(table, tx_node, nonce_prefix);
    if (window->seen == 0)
    {
        window->highest = counter;
        window->seen = 1;
        return MESH_REPLAY_ACCEPT;
    }
    if (counter > window->highest)
    {
        uint64_t advance = counter - window->highest;
        if (advance >= MESH_REPLAY_WINDOW_SIZE)
        {
            window->seen = 1;
        }
        else
        {
            window->seen = (window->seen << advance) | 1;
        }
        window->highest = counter;
        return MESH_REPLAY_ACCEPT;
    }
    uint64_t behind = window->highest - counter;
    if (behind >= MESH_REPLAY_WINDOW_SIZE)
    {
        return MESH_REPLAY_STALE;
    }
    uint64_t bit = UINT64_C(1) << behind;
    if ((window->seen & bit) != 0)
    {
        return MESH_REPLAY_DUPLICATE;
    }
    window->seen |= bit;
    return MESH_REPLAY_ACCEPT;
}

void mesh_counter_block_init(mesh_counter_block_t *block, uint64_t persisted_next)
{
    if (block == NULL)
    {
        return;
    }
    block->next = persisted_next;
    if (persisted_next > UINT64_MAX - MESH_COUNTER_BLOCK_SIZE)
    {
        /* Clamp instead of wrapping: UINT64_MAX stays unused as the exhausted
         * sentinel, so the block can never hand out a value twice. */
        block->limit = UINT64_MAX;
    }
    else
    {
        block->limit = persisted_next + MESH_COUNTER_BLOCK_SIZE;
    }
}

bool mesh_counter_block_take(mesh_counter_block_t *block, uint64_t *out)
{
    if (block == NULL || out == NULL || block->next >= block->limit)
    {
        return false;
    }
    *out = block->next;
    block->next++;
    return true;
}

uint64_t mesh_counter_block_persist(const mesh_counter_block_t *block)
{
    return (block == NULL) ? 0 : block->limit;
}

size_t mesh_replay_table_store(const mesh_replay_table_t *table, uint8_t *out,
                               size_t capacity)
{
    if (!table || !out || capacity < 5) return 0;
    out[0] = 'M'; out[1] = 'R'; out[2] = 'P'; out[3] = '2';
    out[4] = (uint8_t)(table->next % MESH_NODE_LIMIT);
    size_t used = 5;
    for (size_t i = 0; i < MESH_NODE_LIMIT; ++i) {
        const mesh_replay_window_t *w = &table->windows[i];
        if (used + 22 > capacity) return 0;
        out[used++] = (uint8_t)(w->tx_node & 0xFF);
        out[used++] = (uint8_t)(w->tx_node >> 8);
        for (unsigned b = 0; b < 4; ++b) out[used++] = (uint8_t)(w->nonce_prefix >> (b * 8));
        for (unsigned b = 0; b < 8; ++b) out[used++] = (uint8_t)(w->highest >> (b * 8));
        for (unsigned b = 0; b < 8; ++b) out[used++] = (uint8_t)(w->seen >> (b * 8));
    }
    return used;
}

bool mesh_replay_table_load(mesh_replay_table_t *table, const uint8_t *data,
                            size_t length)
{
    if (!table || !data || length < 5) return false;
    if (data[0] != 'M' || data[1] != 'R' || data[2] != 'P' || data[3] != '2') return false;
    if (data[4] >= MESH_NODE_LIMIT) return false;
    if (length < 5 + MESH_NODE_LIMIT * 22) return false;
    mesh_replay_init(table);
    table->next = data[4];
    size_t p = 5;
    for (size_t i = 0; i < MESH_NODE_LIMIT; ++i) {
        mesh_replay_window_t *w = &table->windows[i];
        w->tx_node = (uint16_t)(data[p] | ((uint16_t)data[p + 1] << 8));
        p += 2;
        w->nonce_prefix = 0; w->highest = 0; w->seen = 0;
        for (unsigned b = 0; b < 4; ++b) w->nonce_prefix |= (uint32_t)data[p++] << (b * 8);
        for (unsigned b = 0; b < 8; ++b) w->highest |= (uint64_t)data[p++] << (b * 8);
        for (unsigned b = 0; b < 8; ++b) w->seen |= (uint64_t)data[p++] << (b * 8);
    }
    return true;
}
