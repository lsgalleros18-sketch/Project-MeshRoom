/*
 * node -> account bindings learnt from MESH_TYPE_IDENTITY frames.
 *
 * A node announces each local account at boot and with its HELLO beacon. The
 * table is a cache, not an authority: an entry older than the TTL is ignored, so
 * a node that stops announcing its accounts stops being addressable by name.
 * Only a signature-verified record is addressable; an unsigned one is kept for
 * display but never used to route a message.
 */
#ifndef MESH_IDENTITY_H
#define MESH_IDENTITY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mesh_protocol.h"

#define MESH_IDENTITY_LIMIT 24
#define MESH_IDENTITY_TTL_MS (10u * 60u * 1000u)

typedef struct {
    bool used;
    bool verified;
    uint16_t node;
    char user[MESH_V3_MAX_TO_BYTES + 1];
    uint32_t seen_ms;
} mesh_identity_entry_t;

typedef struct {
    mesh_identity_entry_t entries[MESH_IDENTITY_LIMIT];
} mesh_identity_table_t;

void mesh_identity_init(mesh_identity_table_t *table);

/* Records one announcement. Repeats refresh the entry instead of adding one. */
bool mesh_identity_observe(mesh_identity_table_t *table, uint16_t node,
                           const char *user, size_t length, bool verified,
                           uint32_t now_ms);

/* True when this (user, node) pair has an unexpired verified announcement.
 * Matching on both lets the same username exist on two nodes. */
bool mesh_identity_node(const mesh_identity_table_t *table, const char *user,
                        uint16_t node, uint32_t now_ms);

typedef struct { uint16_t node; char user[MESH_V3_MAX_TO_BYTES + 1]; } mesh_identity_account_t;
/* Every verified, unexpired (user, node) pair, for the recipient picker. */
size_t mesh_identity_accounts(const mesh_identity_table_t *table, uint32_t now_ms,
                              mesh_identity_account_t *out, size_t capacity);

/* Newest unexpired account known to live on this node, verified or not. */
bool mesh_identity_user(const mesh_identity_table_t *table, uint16_t node,
                        uint32_t now_ms, bool *verified, char *out, size_t capacity);

#endif
