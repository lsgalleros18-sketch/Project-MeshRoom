#include "mesh_neighbour.h"

#include <string.h>

void mesh_neighbour_init(mesh_neighbour_table_t *table)
{
    if (table != NULL) memset(table, 0, sizeof *table);
}

void mesh_neighbour_clear(mesh_neighbour_table_t *table)
{
    mesh_neighbour_init(table);
}

/* Free slot first, otherwise the neighbour heard longest ago. */
static mesh_neighbour_t *entry_for(mesh_neighbour_table_t *table, uint16_t node)
{
    mesh_neighbour_t *oldest = NULL;
    for (size_t i = 0; i < MESH_NEIGHBOUR_LIMIT; ++i)
    {
        if (table->entries[i].used && table->entries[i].node == node)
        {
            return &table->entries[i];
        }
    }
    for (size_t i = 0; i < MESH_NEIGHBOUR_LIMIT; ++i)
    {
        if (!table->entries[i].used) return &table->entries[i];
        if (oldest == NULL || table->entries[i].last_heard_ms < oldest->last_heard_ms)
        {
            oldest = &table->entries[i];
        }
    }
    return oldest;
}

/* Integer smoothing would stall while the gap is under the divisor, so a
 * reading always moves at least one dB toward the sample. */
static int16_t smooth(int16_t current, int sample)
{
    int delta = sample - (int)current;
    if (delta == 0) return current;
    int step = delta / MESH_NEIGHBOUR_SMOOTHING;
    if (step == 0) step = delta > 0 ? 1 : -1;
    return (int16_t)((int)current + step);
}

bool mesh_neighbour_observe(mesh_neighbour_table_t *table, uint16_t node,
                            int rssi_dbm, int snr_db, uint32_t now_ms)
{
    if (table == NULL || node == 0) return false;
    mesh_neighbour_t *entry = entry_for(table, node);
    if (entry == NULL) return false;
    if (!entry->used || entry->node != node)
    {
        memset(entry, 0, sizeof *entry);
        entry->used = true;
        entry->node = node;
        entry->rssi_dbm = (int16_t)rssi_dbm;
        entry->snr_db = (int16_t)snr_db;
    }
    else
    {
        entry->rssi_dbm = smooth(entry->rssi_dbm, rssi_dbm);
        entry->snr_db = smooth(entry->snr_db, snr_db);
    }
    entry->last_heard_ms = now_ms;
    entry->missed = 0;
    return true;
}

void mesh_neighbour_tick(mesh_neighbour_table_t *table, uint32_t now_ms)
{
    if (table == NULL) return;
    for (size_t i = 0; i < MESH_NEIGHBOUR_LIMIT; ++i)
    {
        mesh_neighbour_t *entry = &table->entries[i];
        if (!entry->used) continue;
        uint32_t missed = (now_ms - entry->last_heard_ms) / MESH_HELLO_INTERVAL_MS;
        entry->missed = (uint8_t)(missed > 255u ? 255u : missed);
        if (entry->missed >= MESH_NEIGHBOUR_MISSED_DOWN) entry->two_way = false;
    }
}

void mesh_neighbour_mark_two_way(mesh_neighbour_table_t *table, uint16_t node,
                                 bool two_way)
{
    if (table == NULL) return;
    for (size_t i = 0; i < MESH_NEIGHBOUR_LIMIT; ++i)
    {
        if (table->entries[i].used && table->entries[i].node == node)
        {
            table->entries[i].two_way = two_way;
            return;
        }
    }
}

const mesh_neighbour_t *mesh_neighbour_find(const mesh_neighbour_table_t *table,
                                           uint16_t node)
{
    if (table == NULL) return NULL;
    for (size_t i = 0; i < MESH_NEIGHBOUR_LIMIT; ++i)
    {
        if (table->entries[i].used && table->entries[i].node == node)
        {
            return &table->entries[i];
        }
    }
    return NULL;
}

size_t mesh_neighbour_live(const mesh_neighbour_table_t *table)
{
    size_t count = 0;
    if (table == NULL) return 0;
    for (size_t i = 0; i < MESH_NEIGHBOUR_LIMIT; ++i)
    {
        if (table->entries[i].used &&
            table->entries[i].missed < MESH_NEIGHBOUR_MISSED_DOWN) ++count;
    }
    return count;
}

size_t mesh_neighbour_two_way(const mesh_neighbour_table_t *table)
{
    size_t count = 0;
    if (table == NULL) return 0;
    for (size_t i = 0; i < MESH_NEIGHBOUR_LIMIT; ++i)
    {
        if (table->entries[i].used && table->entries[i].two_way) ++count;
    }
    return count;
}

/* Part 4 signal table, in dBm. */
uint8_t mesh_signal_bars(int rssi_dbm)
{
    if (rssi_dbm >= -80) return 4;
    if (rssi_dbm >= -95) return 3;
    if (rssi_dbm >= -110) return 2;
    if (rssi_dbm >= -125) return 1;
    return 0;
}

uint32_t mesh_hello_delay_ms(uint32_t seed)
{
    const uint32_t span = MESH_HELLO_INTERVAL_MS * MESH_HELLO_JITTER_PERCENT / 100u;
    return MESH_HELLO_INTERVAL_MS - span + seed % (2u * span + 1u);
}

size_t mesh_hello_encode(const uint16_t *nodes, size_t count, uint8_t *out,
                         size_t capacity)
{
    if (out == NULL || count > MESH_HELLO_MAX_LISTED) return 0;
    if (capacity < 1u + count * 2u) return 0;
    out[0] = (uint8_t)count;
    for (size_t i = 0; i < count; ++i)
    {
        out[1u + i * 2u] = (uint8_t)(nodes[i] & 0xFFu);
        out[2u + i * 2u] = (uint8_t)(nodes[i] >> 8);
    }
    return 1u + count * 2u;
}

bool mesh_hello_decode(const uint8_t *payload, size_t length, uint16_t *nodes,
                       size_t capacity, size_t *count)
{
    if (payload == NULL || length < 1) return false;
    size_t listed = payload[0];
    if (length != 1u + listed * 2u || listed > capacity) return false;
    for (size_t i = 0; i < listed; ++i)
    {
        uint16_t node = (uint16_t)(payload[1u + i * 2u] | (payload[2u + i * 2u] << 8));
        if (node == 0) return false;
        nodes[i] = node;
    }
    if (count != NULL) *count = listed;
    return true;
}
