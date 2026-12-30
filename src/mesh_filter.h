#ifndef MESH_FILTER_H
#define MESH_FILTER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Packet acceptance rules frozen in MASTERLIST.md C.1:
 *  - a message is identified by (origin_node, origin_seq), which never changes
 *    across hops, so the duplicate cache is keyed by it;
 *  - every transmitter has a 64-counter replay window;
 *  - both persistent counters (origin sequence, nonce counter) reserve 256
 *    values ahead, so a reboot can only skip the unused tail of its block.
 * Nothing here talks to storage or the radio: the caller supplies time, storage
 * for the cache and persists the counter block's returned value.
 */

#define MESH_DEDUP_LIMIT 8192
#define MESH_DEDUP_EXPIRY_MS 600000u
#define MESH_NODE_LIMIT 32
#define MESH_REPLAY_WINDOW_SIZE 64
#define MESH_COUNTER_BLOCK_SIZE 256

/* origin_node is 0 while the slot is free; 0 is not a valid node ID. */
typedef struct {
    uint16_t origin_node;
    uint64_t origin_seq;
    uint32_t seen_ms;
} mesh_dedup_entry_t;

/* 8192 entries of 16 bytes is 128 KiB, which belongs in PSRAM, so the caller
 * owns the storage. */
typedef struct {
    mesh_dedup_entry_t *entries;
    size_t capacity;
    size_t next;
} mesh_dedup_cache_t;

void mesh_dedup_init(mesh_dedup_cache_t *cache, mesh_dedup_entry_t *entries,
                     size_t capacity);
/* true when the message has not been seen inside the expiry window, in which
 * case it is recorded; false when it is a duplicate. */
bool mesh_dedup_observe(mesh_dedup_cache_t *cache, uint16_t origin_node,
                        uint64_t origin_seq, uint32_t now_ms);
typedef enum {
    MESH_REPLAY_ACCEPT = 0,
    MESH_REPLAY_DUPLICATE,
    MESH_REPLAY_STALE
} mesh_replay_result_t;

/* seen bit i is set once counter (highest - i) has been accepted, so bit 0 is
 * the highest counter seen. */
typedef struct {
    uint16_t tx_node; /* 0 while the slot is free */
    uint32_t nonce_prefix;
    uint64_t highest;
    uint64_t seen;
} mesh_replay_window_t;

typedef struct {
    mesh_replay_window_t windows[MESH_NODE_LIMIT];
    size_t next;
} mesh_replay_table_t;

void mesh_replay_init(mesh_replay_table_t *table);
/* Accepts a counter once, rejects a repeat and rejects anything more than 63
 * behind the highest counter seen from that transmitter. The window is keyed
 * by (tx_node, nonce_prefix) so a factory-reset node starts a new window while
 * old frames under its previous prefix stay rejected. */
mesh_replay_result_t mesh_replay_observe(mesh_replay_table_t *table,
                                         uint16_t tx_node, uint32_t nonce_prefix,
                                         uint64_t counter);

/* Save and restore the whole window table as one NVS blob. Store returns the
 * bytes written, or 0 when the buffer is too small. */
#define MESH_REPLAY_BLOB_SIZE (4u + 1u + MESH_NODE_LIMIT * (2u + 4u + 8u + 8u))
size_t mesh_replay_table_store(const mesh_replay_table_t *table, uint8_t *out,
                               size_t capacity);
bool mesh_replay_table_load(mesh_replay_table_t *table, const uint8_t *data,
                            size_t length);

/* A block reserves MESH_COUNTER_BLOCK_SIZE values; persist limit before the
 * first value of the block is used and restart from it after a reboot. */
typedef struct {
    uint64_t next;
    uint64_t limit;
} mesh_counter_block_t;

void mesh_counter_block_init(mesh_counter_block_t *block, uint64_t persisted_next);
bool mesh_counter_block_take(mesh_counter_block_t *block, uint64_t *out);
uint64_t mesh_counter_block_persist(const mesh_counter_block_t *block);

#endif
