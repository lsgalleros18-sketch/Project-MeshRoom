#include "mesh_route.h"
#include "mesh_crypto.h"

#include <string.h>

static bool check_links(const mesh_route_link_t *links, uint8_t num_links)
{
    if (num_links > MESH_ROUTE_MAX_LINKS) return false;
    for (uint8_t i = 0; i < num_links; ++i) {
        if (links[i].neighbor == 0) return false;
        if (links[i].cost == 0 || links[i].cost == MESH_ROUTE_COST_INF) return false;
    }
    return true;
}

bool mesh_route_signed_bytes(uint16_t origin, uint32_t seq, uint32_t issued,
                             const mesh_route_link_t *links, uint8_t num_links,
                             uint8_t *out, size_t capacity, size_t *out_length)
{
    if (!out || !out_length || !check_links(links, num_links)) return false;
    const char domain[] = "MeshRoom-rt-1";
    size_t need = sizeof domain - 1 + 2 + 4 + 4 + 1 + (size_t)num_links * 4;
    if (capacity < need) return false;
    size_t p = 0;
    memcpy(out + p, domain, sizeof domain - 1); p += sizeof domain - 1;
    out[p++] = (uint8_t)(origin >> 8);
    out[p++] = (uint8_t)(origin & 0xff);
    out[p++] = (uint8_t)(seq >> 24);
    out[p++] = (uint8_t)(seq >> 16);
    out[p++] = (uint8_t)(seq >> 8);
    out[p++] = (uint8_t)(seq & 0xff);
    out[p++] = (uint8_t)(issued >> 24);
    out[p++] = (uint8_t)(issued >> 16);
    out[p++] = (uint8_t)(issued >> 8);
    out[p++] = (uint8_t)(issued & 0xff);
    out[p++] = num_links;
    for (uint8_t i = 0; i < num_links; ++i) {
        out[p++] = (uint8_t)(links[i].neighbor >> 8);
        out[p++] = (uint8_t)(links[i].neighbor & 0xff);
        out[p++] = links[i].cost;
        out[p++] = links[i].flags;
    }
    *out_length = p;
    return true;
}

bool mesh_route_encode(const mesh_route_record_t *record,
                       const uint8_t signature[MESH_IDENTITY_SIGNATURE_SIZE],
                       uint8_t *out, size_t capacity, size_t *out_length)
{
    if (!record || !signature || !out || !out_length) return false;
    if (!check_links(record->links, record->num_links)) return false;
    size_t need = 1 + 2 + 4 + 4 + 1 + (size_t)record->num_links * 4 +
                  MESH_IDENTITY_SIGNATURE_SIZE;
    if (capacity < need) return false;
    size_t p = 0;
    out[p++] = 1; /* alg: ECDSA P-256 */
    out[p++] = (uint8_t)(record->origin >> 8);
    out[p++] = (uint8_t)(record->origin & 0xff);
    out[p++] = (uint8_t)(record->seq >> 24);
    out[p++] = (uint8_t)(record->seq >> 16);
    out[p++] = (uint8_t)(record->seq >> 8);
    out[p++] = (uint8_t)(record->seq & 0xff);
    out[p++] = (uint8_t)(record->issued >> 24);
    out[p++] = (uint8_t)(record->issued >> 16);
    out[p++] = (uint8_t)(record->issued >> 8);
    out[p++] = (uint8_t)(record->issued & 0xff);
    out[p++] = record->num_links;
    for (uint8_t i = 0; i < record->num_links; ++i) {
        out[p++] = (uint8_t)(record->links[i].neighbor >> 8);
        out[p++] = (uint8_t)(record->links[i].neighbor & 0xff);
        out[p++] = record->links[i].cost;
        out[p++] = record->links[i].flags;
    }
    memcpy(out + p, signature, MESH_IDENTITY_SIGNATURE_SIZE);
    p += MESH_IDENTITY_SIGNATURE_SIZE;
    *out_length = p;
    return true;
}

bool mesh_route_decode(const uint8_t *payload, size_t length,
                       mesh_route_record_t *record, const uint8_t **signature)
{
    if (!payload || !record || !signature) return false;
    if (length < 1 + 2 + 4 + 4 + 1 + MESH_IDENTITY_SIGNATURE_SIZE) return false;
    size_t p = 0;
    if (payload[p++] != 1) return false; /* alg */
    record->origin = (uint16_t)((payload[p] << 8) | payload[p + 1]); p += 2;
    record->seq = ((uint32_t)payload[p] << 24) | ((uint32_t)payload[p + 1] << 16) |
                  ((uint32_t)payload[p + 2] << 8) | payload[p + 3]; p += 4;
    record->issued = ((uint32_t)payload[p] << 24) | ((uint32_t)payload[p + 1] << 16) |
                     ((uint32_t)payload[p + 2] << 8) | payload[p + 3]; p += 4;
    record->num_links = payload[p++];
    if (record->num_links > MESH_ROUTE_MAX_LINKS) return false;
    if (p + (size_t)record->num_links * 4 + MESH_IDENTITY_SIGNATURE_SIZE != length) return false;
    for (uint8_t i = 0; i < record->num_links; ++i) {
        record->links[i].neighbor = (uint16_t)((payload[p] << 8) | payload[p + 1]); p += 2;
        record->links[i].cost = payload[p++];
        record->links[i].flags = payload[p++];
        if (record->links[i].neighbor == 0) return false;
        if (record->links[i].cost == 0 || record->links[i].cost == MESH_ROUTE_COST_INF) return false;
    }
    *signature = payload + p;
    return true;
}

bool mesh_route_verify(const mesh_route_record_t *record, const uint8_t *signature,
                       const uint8_t pubkey[MESH_IDENTITY_PUBKEY_SIZE])
{
    if (!record || !signature || !pubkey) return false;
    uint8_t msg[256];
    size_t msg_len = 0;
    if (!mesh_route_signed_bytes(record->origin, record->seq, record->issued,
                                 record->links, record->num_links, msg, sizeof msg, &msg_len))
        return false;
    return mesh_crypto_identity_verify(pubkey, msg, msg_len, signature);
}

void mesh_route_table_init(mesh_route_table_t *table)
{
    if (!table) return;
    memset(table, 0, sizeof *table);
}

bool mesh_route_table_observe(mesh_route_table_t *table, const mesh_route_record_t *record,
                             uint32_t now_ms)
{
    if (!table || !record || record->origin == 0) return false;
    if (!check_links(record->links, record->num_links)) return false;
    /* Find existing entry. */
    mesh_route_entry_t *slot = NULL;
    for (size_t i = 0; i < MESH_ROUTE_TABLE_SIZE; ++i) {
        if (table->entries[i].used && table->entries[i].origin == record->origin) {
            if (record->seq <= table->entries[i].seq) return false; /* not newer */
            slot = &table->entries[i];
            break;
        }
    }
    if (!slot) {
        for (size_t i = 0; i < MESH_ROUTE_TABLE_SIZE; ++i) {
            if (!table->entries[i].used) { slot = &table->entries[i]; break; }
        }
    }
    if (!slot) {
        /* Evict the oldest by issued time. */
        size_t oldest = 0;
        for (size_t i = 1; i < MESH_ROUTE_TABLE_SIZE; ++i) {
            if (table->entries[i].issued < table->entries[oldest].issued) oldest = i;
        }
        slot = &table->entries[oldest];
    }
    slot->used = true;
    slot->origin = record->origin;
    slot->seq = record->seq;
    slot->issued = record->issued;
    slot->received = now_ms;
    slot->num_links = record->num_links;
    memcpy(slot->links, record->links, sizeof slot->links);
    /* The map changed: drop all cached decisions so Dijkstra runs again. */
    memset(table->cache, 0, sizeof table->cache);
    return true;
}

bool mesh_route_table_remove(mesh_route_table_t *table, uint16_t origin)
{
    if (!table || origin == 0) return false;
    for (size_t i = 0; i < MESH_ROUTE_TABLE_SIZE; ++i) {
        if (table->entries[i].used && table->entries[i].origin == origin) {
            memset(&table->entries[i], 0, sizeof table->entries[i]);
            /* The map changed: drop all cached decisions so nothing reuses a
             * route that may have depended on the removed node. */
            memset(table->cache, 0, sizeof table->cache);
            return true;
        }
    }
    return false;
}

void mesh_route_table_expire(mesh_route_table_t *table, uint32_t now_ms, uint32_t ttl_ms)
{
    if (!table) return;
    bool removed = false;
    for (size_t i = 0; i < MESH_ROUTE_TABLE_SIZE; ++i) {
        if (table->entries[i].used &&
            (uint32_t)(now_ms - table->entries[i].received) > ttl_ms) {
            memset(&table->entries[i], 0, sizeof table->entries[i]);
            removed = true;
        }
    }
    if (removed) memset(table->cache, 0, sizeof table->cache);
}

bool mesh_route_table_dijkstra(const mesh_route_table_t *table, uint16_t source,
                               uint16_t *node_ids, size_t *node_count,
                               uint16_t *next_hop, uint8_t *cost)
{
    if (!table || !node_ids || !node_count || !next_hop || !cost) return false;
    /* Collect known nodes. */
    size_t n = 0;
    for (size_t i = 0; i < MESH_ROUTE_TABLE_SIZE; ++i) {
        if (table->entries[i].used) node_ids[n++] = table->entries[i].origin;
    }
    *node_count = n;
    /* Find source index. */
    size_t src_idx = n;
    for (size_t i = 0; i < n; ++i) if (node_ids[i] == source) { src_idx = i; break; }
    if (src_idx == n) return false;

    uint8_t dist[MESH_ROUTE_MAX_NODES];
    int16_t nh[MESH_ROUTE_MAX_NODES]; /* index into node_ids, -1 if none */
    bool done[MESH_ROUTE_MAX_NODES];
    for (size_t i = 0; i < n; ++i) {
        dist[i] = MESH_ROUTE_COST_INF;
        nh[i] = -1;
        done[i] = false;
    }
    dist[src_idx] = 0;

    for (size_t iter = 0; iter < n; ++iter) {
        /* Pick nearest undone. */
        size_t u = n;
        uint8_t best = MESH_ROUTE_COST_INF;
        for (size_t i = 0; i < n; ++i) {
            if (!done[i] && dist[i] < best) { best = dist[i]; u = i; }
        }
        if (u == n) break;
        done[u] = true;
        /* Find entry for node_ids[u]. */
        const mesh_route_entry_t *eu = NULL;
        for (size_t i = 0; i < MESH_ROUTE_TABLE_SIZE; ++i) {
            if (table->entries[i].used && table->entries[i].origin == node_ids[u]) { eu = &table->entries[i]; break; }
        }
        if (!eu) continue;
        for (uint8_t l = 0; l < eu->num_links; ++l) {
            uint16_t nb = eu->links[l].neighbor;
            uint8_t w = eu->links[l].cost;
            /* find index of neighbor */
            size_t v = n;
            for (size_t i = 0; i < n; ++i) if (node_ids[i] == nb) { v = i; break; }
            if (v == n) continue; /* unknown router: skip expansion */
            if (done[v]) continue;
            uint16_t nd = (uint16_t)dist[u] + w;
            if (nd > MESH_ROUTE_COST_INF) nd = MESH_ROUTE_COST_INF;
            if (nd < dist[v]) {
                dist[v] = (uint8_t)nd;
                if (u == src_idx) nh[v] = (int16_t)v; /* first hop is the neighbor itself */
                else nh[v] = nh[u];
            }
        }
    }

    for (size_t i = 0; i < n; ++i) {
        cost[i] = dist[i];
        if (nh[i] >= 0) next_hop[i] = node_ids[nh[i]];
        else next_hop[i] = (i == src_idx) ? source : 0;
    }
    /* Source's own next_hop is itself (0 convention: 0 means none); set 0. */
    next_hop[src_idx] = 0;
    return true;
}

uint16_t mesh_route_table_next_hop(mesh_route_table_t *table, uint16_t source,
                                    uint16_t destination, uint8_t hysteresis)
{
    if (!table || source == 0 || destination == 0 || source == destination) return 0;
    uint16_t ids[MESH_ROUTE_MAX_NODES];
    size_t n = 0;
    uint16_t nh[MESH_ROUTE_MAX_NODES];
    uint8_t cost[MESH_ROUTE_MAX_NODES];
    if (!mesh_route_table_dijkstra(table, source, ids, &n, nh, cost)) return 0;
    /* Find destination index. */
    size_t dst_idx = n;
    for (size_t i = 0; i < n; ++i) if (ids[i] == destination) { dst_idx = i; break; }
    if (dst_idx == n) return 0;
    uint16_t candidate_nh = nh[dst_idx];
    uint8_t candidate_cost = cost[dst_idx];
    if (candidate_cost >= MESH_ROUTE_COST_INF) candidate_nh = 0;

    /* Cache lookup. */
    size_t cache_slot = MESH_ROUTE_TABLE_SIZE;
    for (size_t i = 0; i < MESH_ROUTE_TABLE_SIZE; ++i) {
        if (table->cache[i].used && table->cache[i].src == source &&
            table->cache[i].dst == destination) { cache_slot = i; break; }
    }
    uint16_t current_nh = 0;
    uint8_t current_cost = MESH_ROUTE_COST_INF;
    if (cache_slot < MESH_ROUTE_TABLE_SIZE) {
        current_nh = table->cache[cache_slot].next_hop;
        current_cost = table->cache[cache_slot].cost;
    }

    bool switch_route = mesh_route_hysteresis_switch(current_nh, current_cost,
                                                     candidate_nh, candidate_cost, hysteresis);

    uint16_t chosen = switch_route ? candidate_nh : current_nh;
    uint8_t chosen_cost = switch_route ? candidate_cost : current_cost;
    /* If current is unreachable but candidate reachable, force switch. */
    if (current_cost >= MESH_ROUTE_COST_INF && candidate_cost < MESH_ROUTE_COST_INF) {
        chosen = candidate_nh; chosen_cost = candidate_cost; switch_route = true;
    }
    /* If candidate unreachable, keep current only if reachable; else 0. */
    if (candidate_cost >= MESH_ROUTE_COST_INF && current_cost >= MESH_ROUTE_COST_INF) {
        chosen = 0; chosen_cost = MESH_ROUTE_COST_INF;
    }

    /* Store cache. */
    if (cache_slot == MESH_ROUTE_TABLE_SIZE) {
        for (size_t i = 0; i < MESH_ROUTE_TABLE_SIZE; ++i) {
            if (!table->cache[i].used) { cache_slot = i; break; }
        }
        if (cache_slot == MESH_ROUTE_TABLE_SIZE) cache_slot = 0; /* overwrite first */
    }
    table->cache[cache_slot].used = true;
    table->cache[cache_slot].src = source;
    table->cache[cache_slot].dst = destination;
    table->cache[cache_slot].next_hop = chosen;
    table->cache[cache_slot].cost = chosen_cost;
    return chosen;
}

bool mesh_route_should_relay(mesh_route_table_t *table, uint16_t self,
                             const mesh_v3_frame_t *frame)
{
    if (!frame || self == 0) return false;
    /* Basic relay conditions: not for us, not from us, hop left. */
    if (frame->destination_node == self) return false;
    if (frame->origin_node == self) return false;
    if (frame->remaining_hops <= 1) return false;
    /* Broadcasts always flood. */
    if (frame->destination_node == 0) return true;
    /* No table or no route: flood fallback. */
    if (!table) return true;
    uint16_t nh = mesh_route_table_next_hop(table, frame->tx_node, frame->destination_node,
                                            MESH_ROUTE_HYSTERESIS);
    if (nh == 0) return true; /* no route known: flood */
    return nh == self;
}

bool mesh_route_record_acceptable(const mesh_route_record_t *record, uint16_t origin_node)
{
    if (!record || !origin_node || origin_node > 9999) return false;
    if (record->origin != origin_node || record->num_links > MESH_ROUTE_MAX_LINKS) return false;
    for (unsigned i = 0; i < record->num_links; ++i) {
        const mesh_route_link_t *l = &record->links[i];
        if (!l->neighbor || l->neighbor > 9999 || l->neighbor == record->origin) return false;
        if (l->cost == 0 || l->cost >= MESH_ROUTE_COST_INF) return false;
        if (l->flags & (uint8_t)~MESH_ROUTE_FLAG_TWO_WAY) return false;
    }
    return true;
}

bool mesh_route_hysteresis_switch(uint16_t current_next_hop, uint8_t current_cost,
                                  uint16_t candidate_next_hop, uint8_t candidate_cost,
                                  uint8_t threshold)
{
    if (current_next_hop == 0) return candidate_next_hop != 0; /* no current route */
    if (candidate_next_hop == 0) return false; /* candidate has no route */
    if (current_cost >= MESH_ROUTE_COST_INF) return candidate_cost < MESH_ROUTE_COST_INF;
    if (candidate_cost >= MESH_ROUTE_COST_INF) return false;
    /* switch only if candidate is cheaper by at least threshold */
    return (uint16_t)candidate_cost + threshold < current_cost;
}
