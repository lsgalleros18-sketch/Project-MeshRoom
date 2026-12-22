/* Recipient-side mailbox: messages this node has received and keeps for the
 * accounts it hosts, so a sender can later ask whether one arrived and a
 * recipient can fetch it after a reboot or a long absence.
 *
 * Entries keep the already-encoded v3 payload (sealed or clear), so a sealed
 * DM stays sealed and needs no re-encoding. Persisted as one NVS blob.
 *
 * Lifetimes: pending mail lives longer than history (14 days by default);
 * history may be evicted before a mailbox entry does. An entry whose lifetime
 * has elapsed is dropped by mesh_mailbox_expire(); with an unknown clock
 * (now_ms == 0) expiry is deferred rather than guessed.
 *
 * shortcut: entries are not ACKed and there is no read receipt; a sender query
 * only reports presence, not delivery to a human. Upgrade when receipts land.
 */
#ifndef MESH_MAILBOX_H
#define MESH_MAILBOX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mesh_protocol.h"

#define MESH_MAILBOX_SLOTS 8
/* 14 days: pending mail outlives the 7-day history window. */
#define MESH_MAILBOX_DEFAULT_LIFETIME_MS (14u * 24u * 60u * 60u * 1000u)
#define MESH_MAILBOX_SHORT_LIFETIME_MS   (7u * 24u * 60u * 60u * 1000u)
#define MESH_MAILBOX_LONG_LIFETIME_MS    (30u * 24u * 60u * 60u * 1000u)
/* Worst case: header + 8 * (4+4+4+4+1+24+1+207) bytes. */
#define MESH_MAILBOX_BLOB_MAX (3 + MESH_MAILBOX_SLOTS * (20 + MESH_V3_MAX_TO_BYTES + MESH_V3_MAX_PAYLOAD))

typedef struct {
    bool used;
    uint16_t sender_node;
    uint32_t message_id;
    char recipient[MESH_V3_MAX_TO_BYTES + 1];
    uint32_t arrived_ms;
    uint32_t expires_ms;   /* 0 means "no expiry while time is unknown" */
    bool read;             /* recipient marked it read */
    uint8_t length;
    uint8_t payload[MESH_V3_MAX_PAYLOAD];
} mesh_mailbox_entry_t;

typedef struct {
    mesh_mailbox_entry_t entries[MESH_MAILBOX_SLOTS];
} mesh_mailbox_t;

void mesh_mailbox_init(mesh_mailbox_t *mailbox);

/* Stores one payload. A repeat of the same sender and message id is ignored;
 * a full mailbox drops its oldest entry to make room. lifetime_ms == 0 uses
 * MESH_MAILBOX_DEFAULT_LIFETIME_MS. Returns false on bad input. */
bool mesh_mailbox_add(mesh_mailbox_t *mailbox, uint16_t sender_node,
                      const char *recipient, uint32_t message_id,
                      const uint8_t *payload, size_t length,
                      uint32_t now_ms, uint32_t lifetime_ms);

/* Sender query: is this message present in the mailbox? */
bool mesh_mailbox_has(const mesh_mailbox_t *mailbox, uint16_t sender_node,
                      uint32_t message_id);

/* Sender query with payload copy. Returns false when absent or too small. */
bool mesh_mailbox_query(const mesh_mailbox_t *mailbox, uint16_t sender_node,
                        uint32_t message_id, uint8_t *payload, size_t capacity,
                        size_t *length, char *recipient, size_t recipient_capacity);

/* Drops entries whose lifetime has elapsed. now_ms == 0 leaves everything. */
void mesh_mailbox_expire(mesh_mailbox_t *mailbox, uint32_t now_ms);

unsigned mesh_mailbox_count(const mesh_mailbox_t *mailbox);

size_t mesh_mailbox_serialize(const mesh_mailbox_t *mailbox, uint8_t *out,
                              size_t capacity);
bool mesh_mailbox_load(mesh_mailbox_t *mailbox, const uint8_t *data,
                       size_t length);

#endif
