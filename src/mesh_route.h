/* Signed link-state records and the route table built from them.
 *
 * A node periodically signs a list of its direct links (neighbour, cost,
 * two-way flag) with its identity key. Peers verify the record against the
 * pinned key, store the newest record per origin, and run Dijkstra over the
 * resulting graph. Hysteresis keeps a route from flapping when two paths are
 * nearly equal.
 *
 * This module is pure data: radio_task sends and expires records,
 * protocol_handlers verifies and stores them, message_receive applies the
 * next-hop decision, and the web layer reads the table via route_for_web. */
#ifndef MESH_ROUTE_H
#define MESH_ROUTE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mesh_protocol.h"

#define MESH_ROUTE_MAX_LINKS 8
#define MESH_ROUTE_TABLE_SIZE 16
#define MESH_ROUTE_MAX_NODES MESH_ROUTE_TABLE_SIZE
#define MESH_ROUTE_COST_INF 255u
#define MESH_ROUTE_HYSTERESIS 2u
#define MESH_ROUTE_RECORD_TTL_MS 300000u

#define MESH_ROUTE_FLAG_TWO_WAY 0x01u

typedef struct {
    uint16_t neighbor;
    uint8_t cost;   /* 1..254, MESH_ROUTE_COST_INF means unreachable */
    uint8_t flags;
} mesh_route_link_t;

typedef struct {
    uint16_t origin;
    uint32_t seq;
    uint32_t issued;
    uint8_t num_links;
    mesh_route_link_t links[MESH_ROUTE_MAX_LINKS];
} mesh_route_record_t;

typedef struct {
    bool used;
    uint16_t origin;
    uint32_t seq;
    uint32_t issued;
    uint32_t received; /* local time when this record was observed */
    uint8_t num_links;
    mesh_route_link_t links[MESH_ROUTE_MAX_LINKS];
} mesh_route_entry_t;

typedef struct {
    mesh_route_entry_t entries[MESH_ROUTE_TABLE_SIZE];
    /* Last chosen next hop per (source, destination), for hysteresis. */
    struct { bool used; uint16_t src; uint16_t dst; uint16_t next_hop; uint8_t cost; }
        cache[MESH_ROUTE_TABLE_SIZE];
} mesh_route_table_t;

/* Encode a record followed by its 64-byte signature. */
bool mesh_route_encode(const mesh_route_record_t *record,
                       const uint8_t signature[MESH_IDENTITY_SIGNATURE_SIZE],
                       uint8_t *out, size_t capacity, size_t *out_length);

/* Decode. *signature points into `payload`. Returns false on any malformed input. */
bool mesh_route_decode(const uint8_t *payload, size_t length,
                       mesh_route_record_t *record, const uint8_t **signature);

/* Bytes a record's origin signs. */
bool mesh_route_signed_bytes(uint16_t origin, uint32_t seq, uint32_t issued,
                             const mesh_route_link_t *links, uint8_t num_links,
                             uint8_t *out, size_t capacity, size_t *out_length);

/* Verify a decoded record against a pinned public key. */
bool mesh_route_verify(const mesh_route_record_t *record, const uint8_t *signature,
                       const uint8_t pubkey[MESH_IDENTITY_PUBKEY_SIZE]);

/* Shape and origin check before signature verification: the record must claim
 * the node that transmitted it and carry valid link entries. */
bool mesh_route_record_acceptable(const mesh_route_record_t *record, uint16_t origin_node);

void mesh_route_table_init(mesh_route_table_t *table);

/* Accept a record only if it is newer than the one stored for its origin.
 * `now_ms` is the local time of receipt, stored for expiry. Returns true when
 * it replaced or added an entry. */
bool mesh_route_table_observe(mesh_route_table_t *table, const mesh_route_record_t *record,
                             uint32_t now_ms);

/* Drop entries older than ttl_ms. Invalidates the cache for removed entries. */
void mesh_route_table_expire(mesh_route_table_t *table, uint32_t now_ms, uint32_t ttl_ms);

bool mesh_route_table_remove(mesh_route_table_t *table, uint16_t origin);

/* Dijkstra from `source` over the known nodes. Fills next_hop[dest_index] with
 * the first hop toward that destination (0 if unreachable) and cost[dest_index]
 * with the total cost (MESH_ROUTE_COST_INF if unreachable). `node_ids` must
 * hold at least MESH_ROUTE_TABLE_SIZE entries; on return *node_count is the
 * number of known nodes and node_ids[0..*node_count) are their ids in index
 * order. Returns false if source is unknown. */
bool mesh_route_table_dijkstra(const mesh_route_table_t *table, uint16_t source,
                               uint16_t *node_ids, size_t *node_count,
                               uint16_t *next_hop, uint8_t *cost);

/* Pick the next hop for (source, destination), applying hysteresis against the
 * cached choice. Updates the cache and returns 0 if there is no route. */
uint16_t mesh_route_table_next_hop(mesh_route_table_t *table, uint16_t source,
                                    uint16_t destination, uint8_t hysteresis);

/* Pure hysteresis test: should the candidate replace the current route? */
bool mesh_route_hysteresis_switch(uint16_t current_next_hop, uint8_t current_cost,
                                  uint16_t candidate_next_hop, uint8_t candidate_cost,
                                  uint8_t threshold);

/* Should this node relay a received DATA frame? Broadcasts and unknown routes
 * fall back to flooding (true when the relay conditions hold); otherwise the
 * frame is relayed only if self is the computed next hop from the transmitter
 * toward the destination. */
bool mesh_route_should_relay(mesh_route_table_t *table, uint16_t self,
                             const mesh_v3_frame_t *frame);

#endif
