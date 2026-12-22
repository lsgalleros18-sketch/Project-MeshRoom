/*
 * DMs that never got an ACK, held for a retry when the destination is heard.
 *
 * Entries keep the already-encoded v3 payload, so a sealed DM stays sealed and a
 * plaintext one needs no re-encoding. Persisted as one NVS blob, four slots,
 * oldest dropped first.
 *
 * shortcut: a replay takes a pending slot, so an ACK clears the entry and an
 * expiry backs it off, but it still creates no history record, so the sender
 * keeps the original "Failed" status even when the replay lands; upgrade when
 * the manager can park a slot after the last attempt instead of releasing it.
 */
#ifndef MESH_OUTBOX_H
#define MESH_OUTBOX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mesh_protocol.h"

#define MESH_OUTBOX_SLOTS 4
#define MESH_OUTBOX_BLOB_MAX (3 + MESH_OUTBOX_SLOTS * (13 + MESH_V3_MAX_PAYLOAD))
/* Replays per entry before it is given up on. The original send already spent
 * three ACK attempts, so this is the off-air retry budget on top of those. */
#define MESH_OUTBOX_MAX_REPLAYS 4
/* Backoff doubles per replay: 1, 2, 4, then held at 8 minutes. */
#define MESH_OUTBOX_BACKOFF_MS 60000u
#define MESH_OUTBOX_BACKOFF_MAX_MS (8u * 60u * 1000u)
/* An entry this old has failed for long enough that the UI says so. */
#define MESH_OUTBOX_STALE_MS (24u * 60u * 60u * 1000u)
/* How much accrued age to lose in a power cut: the radio loop folds the run into
 * the entries this often so a reboot keeps the age. */
#define MESH_OUTBOX_AGE_SAVE_MS (60u * 60u * 1000u)

typedef struct {
    bool used;
    uint16_t node;
    /* Origin sequence low word of the attempt that failed. Replays carry a fresh
     * sequence, so this names the original send, which is what a startup mailbox
     * query asks the destination about. */
    uint32_t message_id;
    uint8_t attempts;     /* replays already made */
    uint32_t retry_at_ms; /* uptime deadline; 0 means no wait */
    /* Queued time accrued while running, plus the uptime it was last measured
     * at. A reboot keeps the first and re-stamps the second, so the age survives
     * a restart with no wall clock. Time spent powered off cannot be counted, so
     * the age is a lower bound, not a date. */
    uint32_t age_ms;
    uint32_t stamp_ms;
    uint8_t length;
    uint8_t payload[MESH_V3_MAX_PAYLOAD];
} mesh_outbox_entry_t;

typedef struct {
    mesh_outbox_entry_t entries[MESH_OUTBOX_SLOTS];
} mesh_outbox_t;

void mesh_outbox_init(mesh_outbox_t *outbox);

/* Queues one payload. A repeat of the same node and bytes is ignored; a full
 * queue drops its oldest entry to make room. */
bool mesh_outbox_add(mesh_outbox_t *outbox, uint16_t node, const uint8_t *payload,
                     size_t length, uint32_t now_ms);

/* Same, remembering which message the entry is a retry of. */
bool mesh_outbox_add_id(mesh_outbox_t *outbox, uint16_t node, uint32_t message_id,
                        const uint8_t *payload, size_t length, uint32_t now_ms);

/* Copies the oldest entry for this node that may be attempted now: replays left
 * and its backoff elapsed. The entry stays queued until mesh_outbox_drop() or
 * mesh_outbox_backoff() settles it. False when nothing is due. */
bool mesh_outbox_take(const mesh_outbox_t *outbox, uint16_t node, uint32_t now_ms,
                      uint8_t *payload, size_t capacity, size_t *length,
                      uint32_t *message_id);

/* Keeps an entry out of the replay path until until_ms, so a replay the manager
 * is still waiting for an ACK on is not handed out a second time. */
bool mesh_outbox_hold(mesh_outbox_t *outbox, uint16_t node, uint32_t message_id,
                      uint32_t until_ms);

/* A replay could not be sent: counts it and sets the next deadline. True when
 * the entry was dropped because the replay budget is spent, so nothing retries
 * a destination that never comes back. */
bool mesh_outbox_backoff(mesh_outbox_t *outbox, uint16_t node, uint32_t message_id,
                         uint32_t now_ms);

/* Takes one entry by node and message id, removing it. Used when the
 * destination answers that the message is in its mailbox. */
bool mesh_outbox_drop(mesh_outbox_t *outbox, uint16_t node, uint32_t message_id);

/* Copies entries out for a startup query without removing them. */
size_t mesh_outbox_snapshot(const mesh_outbox_t *outbox, mesh_outbox_entry_t *out,
                            size_t capacity);

unsigned mesh_outbox_count(const mesh_outbox_t *outbox);

/* Entries queued longer than MESH_OUTBOX_STALE_MS, and the age of the oldest of
 * them in ms, so the UI can say how long a message has been failing. The age
 * adds up across reboots; it saturates at MESH_OUTBOX_STALE_MS. */
unsigned mesh_outbox_stale(const mesh_outbox_t *outbox, uint32_t now_ms,
                           uint32_t *oldest_ms);

/* Folds the current run into each entry's age so the next save carries it; true
 * when an entry accrued MESH_OUTBOX_AGE_SAVE_MS, so the caller saves then. */
bool mesh_outbox_age_refresh(mesh_outbox_t *outbox, uint32_t now_ms);

/* `now_ms` folds the current run into each entry's age before it is written. */
size_t mesh_outbox_serialize(const mesh_outbox_t *outbox, uint8_t *out, size_t capacity,
                             uint32_t now_ms);
bool mesh_outbox_load(mesh_outbox_t *outbox, const uint8_t *data, size_t length,
                      uint32_t now_ms);

#endif
