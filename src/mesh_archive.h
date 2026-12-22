/*
 * Batch envelope for the SD archive: several records are written with one write
 * and one fsync, under a header line that checksums the batch.
 *
 * The records keep their own format (JSON line + CRC + newline), so a reader
 * that does not know about batches skips the "@BLK" line and still parses every
 * record; a reader that knows verifies the batch checksum and reports a torn
 * write once instead of once per record.
 */
#ifndef MESH_ARCHIVE_H
#define MESH_ARCHIVE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MESH_ARCHIVE_BATCH_RECORDS 4
#define MESH_ARCHIVE_RECORD_MAX 1536
/* Room for a worst-case record plus the usual ones, not four worst cases: the
 * buffer is static RAM on a node that has little to spare. */
#define MESH_ARCHIVE_PAYLOAD_MAX (2 * MESH_ARCHIVE_RECORD_MAX)
/* Header is "@BLK <records> <crc32:8 hex> <length>\n"; the space is reserved at
 * the front of the buffer so a batch is still one write. */
#define MESH_ARCHIVE_HEADER_MAX 32

typedef struct {
    /* Writes exactly length bytes and returns length, or -1 on any failure. */
    long (*write)(void *ctx, const void *data, size_t length);
    void *ctx;
} mesh_archive_io_t;

typedef struct {
    const mesh_archive_io_t *io;
    char buffer[MESH_ARCHIVE_HEADER_MAX + MESH_ARCHIVE_PAYLOAD_MAX];
    size_t used;          /* payload bytes buffered, excluding the header space */
    unsigned records;
    unsigned long failed_writes;
} mesh_archive_t;

void mesh_archive_init(mesh_archive_t *archive, const mesh_archive_io_t *io);

/* Buffers one record, writing the batch first when this record would overflow
 * it, so a record is never split across batches. False when that write failed:
 * the batch is still held, so the next flush retries it. */
bool mesh_archive_add(mesh_archive_t *archive, const char *record, size_t length);

/* Writes and clears whatever is buffered. True when nothing was pending or the
 * write succeeded; a failed write keeps the batch for the next attempt. */
bool mesh_archive_flush(mesh_archive_t *archive);

bool mesh_archive_pending(const mesh_archive_t *archive);
unsigned mesh_archive_records(const mesh_archive_t *archive);

typedef struct {
    unsigned records;
    uint32_t payload_length;
    uint32_t crc;
} mesh_archive_block_t;

/* Reads one batch header line, newline included or not. False when the line is
 * not a well-formed batch header. */
bool mesh_archive_read_header(const char *line, size_t length, mesh_archive_block_t *out);
/* True when the payload bytes are the ones the header was written for. */
bool mesh_archive_verify(const mesh_archive_block_t *block, const void *payload, size_t length);

#endif
