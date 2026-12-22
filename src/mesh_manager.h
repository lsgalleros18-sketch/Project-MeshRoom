#ifndef MESH_MANAGER_H
#define MESH_MANAGER_H

#include "mesh_protocol.h"

#define MESH_PENDING_CAPACITY 8
#define MESH_DUPLICATE_CAPACITY 16
#define MESH_ACK_PRIORITY_BURST 3

/* ACK wait window for the first attempt. Each retry doubles it: 2 s, 4 s, 8 s. */
#define MESH_ACK_TIMEOUT_MS 2000U
/* Attempt 1 is the initial transmission, so two retries follow it. */
#define MESH_MAX_TX_ATTEMPTS 3

typedef enum { MESH_TX_NONE, MESH_TX_DATA, MESH_TX_ACK } mesh_tx_kind_t;

typedef enum { MESH_SLOT_FREE, MESH_SLOT_RESERVED, MESH_SLOT_QUEUED, MESH_SLOT_PENDING, MESH_SLOT_DELIVERED, MESH_SLOT_FAILED } mesh_slot_state_t;
typedef struct {
    mesh_slot_state_t state;
    uint32_t message_id;
    uint32_t local_handle;
    char source[MESH_NODE_ID_LEN + 1];
    char destination[MESH_NODE_ID_LEN + 1];
    uint64_t origin_seq; /* v3 identity; message_id is its low 32 bits */
    uint8_t payload[MESH_MAX_PAYLOAD];
    uint8_t payload_length;
    uint8_t retry_count;
    uint64_t tx_done_timestamp_ms;
} mesh_pending_entry_t;
typedef struct { mesh_pending_entry_t pending[MESH_PENDING_CAPACITY]; uint32_t next_id; } mesh_manager_t;
typedef struct { char source[MESH_NODE_ID_LEN + 1]; uint32_t message_id; bool occupied; } mesh_duplicate_entry_t;
typedef struct { mesh_duplicate_entry_t entries[MESH_DUPLICATE_CAPACITY]; size_t next; } mesh_duplicate_cache_t;
typedef struct { bool deliver; bool acknowledge; bool duplicate; } mesh_duplicate_decision_t;

/*
 * One entry per pending slot that reached its ACK deadline. The caller owns the
 * follow-up: re-transmit the stored payload when retry is true, or notify the
 * UI and release the slot when it is false.
 */
typedef struct {
    size_t slot;
    uint32_t message_id;
    uint64_t origin_seq;
    uint32_t local_handle;
    bool retry;
    char source[MESH_NODE_ID_LEN + 1];
    char destination[MESH_NODE_ID_LEN + 1];
    uint8_t payload[MESH_MAX_PAYLOAD];
    uint8_t payload_length;
} mesh_expire_result_t;

void mesh_manager_init(mesh_manager_t *manager, uint32_t seed);
uint32_t mesh_manager_broadcast_id(mesh_manager_t *manager);
int mesh_manager_reserve(mesh_manager_t *manager, const char *source, const char *destination,
                         const uint8_t *payload, size_t length, uint32_t *id);
void mesh_manager_commit(mesh_manager_t *manager, size_t slot);
void mesh_manager_release(mesh_manager_t *manager, size_t slot);
void mesh_manager_tx_done(mesh_manager_t *manager, uint32_t id, uint64_t timestamp_ms);
void mesh_manager_tx_failed(mesh_manager_t *manager, uint32_t id);
bool mesh_manager_ack(mesh_manager_t *manager, const char *local_id, const mesh_packet_t *ack, uint32_t *local_handle);
/* Protocol v3 has no 32-bit message ID: the ACK names (origin node, origin seq)
 * and the pending slot is found by the sequence's low 32 bits plus the peer. */
bool mesh_manager_acknowledge(mesh_manager_t *manager, uint32_t origin_seq_low,
                              const char *from, uint32_t *local_handle);
size_t mesh_manager_expire(mesh_manager_t *manager, uint64_t now_ms,
                           mesh_expire_result_t *out, size_t capacity);
void mesh_manager_defer(mesh_manager_t *manager, size_t slot, uint64_t now_ms);
bool mesh_duplicate_seen(const mesh_duplicate_cache_t *cache, const char *source, uint32_t id);
void mesh_duplicate_add(mesh_duplicate_cache_t *cache, const char *source, uint32_t id);
mesh_duplicate_decision_t mesh_duplicate_decide(const mesh_duplicate_cache_t *cache,
                                                const char *source, uint32_t id, bool broadcast);
mesh_tx_kind_t mesh_tx_select(bool data_waiting, bool ack_waiting, uint8_t completed_acks);
uint8_t mesh_tx_attempt_completed(mesh_tx_kind_t kind, uint8_t completed_acks);

#endif
