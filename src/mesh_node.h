#ifndef MESH_NODE_H
#define MESH_NODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mesh_crypto.h"
#include "mesh_filter.h"
#include "mesh_neighbour.h"
#include "mesh_protocol.h"
#include "mesh_relay.h"

/* One node's frame-acceptance pipeline. The firmware and the host simulation
 * both call mesh_node_receive(), so the security order is tested off-target:
 * parse, authenticate, replay window, duplicate cache, relay decision. */
typedef struct {
    uint16_t self;
    uint32_t nonce_prefix;
    const mesh_crypto_key_t *key;
    mesh_dedup_cache_t dedup;
    mesh_replay_table_t replay;
    mesh_neighbour_table_t neighbour_table;
} mesh_node_t;

typedef enum {
    MESH_NODE_MALFORMED,
    MESH_NODE_IGNORED,      /* relayed echo of our own frame */
    MESH_NODE_UNAUTHENTICATED,
    MESH_NODE_REPLAY,
    MESH_NODE_ID_CLASH,     /* authenticated frame with our id and another prefix */
    MESH_NODE_ACCEPTED,     /* first time seen */
    MESH_NODE_DUPLICATE
} mesh_node_status_t;

typedef struct {
    mesh_node_status_t status;
    bool deliver;
    bool acknowledge;
    bool relay;
    uint32_t delay_ms;
} mesh_node_result_t;

void mesh_node_init(mesh_node_t *node, uint16_t self, uint32_t nonce_prefix,
                    const mesh_crypto_key_t *key, mesh_dedup_entry_t *entries,
                    size_t capacity);

/* frame is opened in place; parsed carries the header and plaintext payload. */
mesh_node_result_t mesh_node_receive(mesh_node_t *node, uint8_t *frame,
                                     size_t length, uint32_t now_ms,
                                     mesh_v3_frame_t *parsed);

/* Serialize then seal. out needs MESH_V3_FRAME_SIZE(payload_length) bytes. */
bool mesh_node_seal(const mesh_crypto_key_t *key, const mesh_v3_frame_t *frame,
                    uint8_t *out, size_t capacity, size_t *out_length);

#endif
