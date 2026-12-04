/*
 * Bounded broadcast history in flash: a ring of count-capped JSONL segments.
 * Each segment holds at most MESH_BROADCAST_SEGMENT_RECORDS; once the ring has
 * MESH_BROADCAST_SEGMENTS files, starting the next segment deletes the oldest
 * file. Adding a broadcast therefore writes one batch and never rewrites the
 * retained history. MESH_BROADCAST_KEEP is the newest count recovery returns.
 *
 * A power cut can leave a torn line or a batch header with no payload at the
 * end of a segment; the next open truncates back to the last complete block so
 * later appends are readable. Records are only counted after a batch is on
 * flash.
 */
#ifndef MESH_BROADCAST_HISTORY_H
#define MESH_BROADCAST_HISTORY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mesh_storage.h"

#define MESH_BROADCAST_KEEP 500
#define MESH_BROADCAST_SEGMENT_RECORDS 100
/* Six segments of 100 keep at least KEEP records after the oldest file goes. */
#define MESH_BROADCAST_SEGMENTS 6

/* Opens the store and repairs each segment's torn tail.
 * Returns the retained record count, or -1 when the store cannot be used. */
int mesh_broadcast_open(void);
bool mesh_broadcast_ready(void);
/* Buffers one record; it counts only when the batch reaches flash. */
bool mesh_broadcast_add(const mesh_storage_message_t *message, uint32_t boot_id,
                        uint32_t seq, uint64_t t_us);
unsigned mesh_broadcast_pending(void);
bool mesh_broadcast_flush(void);
/* Copies the newest up to `capacity` valid records, oldest first. */
size_t mesh_broadcast_recover(mesh_storage_message_t *out, size_t capacity, size_t *skipped);
void mesh_broadcast_close(void);
bool mesh_broadcast_clear(void);

/* Pure: how many of the oldest valid records to drop to keep the newest `keep`. */
size_t mesh_broadcast_skip(size_t valid, size_t keep);

#endif
