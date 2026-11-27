#include "mesh_archive.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mesh_storage.h"

#define ARCHIVE_MAGIC "@BLK "

void mesh_archive_init(mesh_archive_t *archive, const mesh_archive_io_t *io)
{
    if (!archive) return;
    memset(archive, 0, sizeof *archive);
    archive->io = io;
}

bool mesh_archive_pending(const mesh_archive_t *archive)
{
    return archive && archive->used > 0;
}

unsigned mesh_archive_records(const mesh_archive_t *archive)
{
    return archive ? archive->records : 0;
}

static bool archive_write(mesh_archive_t *archive)
{
    if (!archive || !archive->used) return true;
    if (!archive->io || !archive->io->write) {
        ++archive->failed_writes;
        return false;
    }
    char *payload = archive->buffer + MESH_ARCHIVE_HEADER_MAX;
    uint32_t crc = mesh_storage_crc32((const uint8_t *)payload, archive->used);
    int header = snprintf(archive->buffer, MESH_ARCHIVE_HEADER_MAX + 1, "%s%u %08x %u\n",
                          ARCHIVE_MAGIC, archive->records, (unsigned)crc,
                          (unsigned)archive->used);
    if (header <= 0 || (size_t)header > MESH_ARCHIVE_HEADER_MAX) {
        ++archive->failed_writes;
        return false;
    }
    /* Slide the payload up behind the header text, then the whole block is one
     * contiguous write starting at the front of the buffer. */
    memmove(archive->buffer + header, payload, archive->used);
    size_t length = (size_t)header + archive->used;
    if (archive->io->write(archive->io->ctx, archive->buffer, length) != (long)length) {
        ++archive->failed_writes;
        return false;
    }
    archive->used = 0;
    archive->records = 0;
    return true;
}

bool mesh_archive_add(mesh_archive_t *archive, const char *record, size_t length)
{
    if (!archive || !record || !length || length > MESH_ARCHIVE_RECORD_MAX) return false;
    if (archive->records >= MESH_ARCHIVE_BATCH_RECORDS ||
        archive->used + length > MESH_ARCHIVE_PAYLOAD_MAX) {
        /* A full batch is written first: the retry then carries this record. */
        if (!archive_write(archive)) return false;
    }
    char *payload = archive->buffer + MESH_ARCHIVE_HEADER_MAX;
    memcpy(payload + archive->used, record, length);
    archive->used += length;
    ++archive->records;
    return true;
}

bool mesh_archive_flush(mesh_archive_t *archive)
{
    return archive_write(archive);
}

bool mesh_archive_read_header(const char *line, size_t length, mesh_archive_block_t *out)
{
    if (!line || !out || length <= strlen(ARCHIVE_MAGIC)) return false;
    if (memcmp(line, ARCHIVE_MAGIC, strlen(ARCHIVE_MAGIC)) != 0) return false;
    unsigned records = 0, payload = 0;
    char crc_text[9] = {0};
    if (sscanf(line + strlen(ARCHIVE_MAGIC), "%u %8[0-9a-fA-F] %u", &records, crc_text,
               &payload) != 3) return false;
    if (!records || records > MESH_ARCHIVE_BATCH_RECORDS) return false;
    if (!payload || payload > MESH_ARCHIVE_PAYLOAD_MAX) return false;
    out->records = records;
    out->payload_length = payload;
    out->crc = (uint32_t)strtoul(crc_text, NULL, 16);
    return true;
}

bool mesh_archive_verify(const mesh_archive_block_t *block, const void *payload, size_t length)
{
    if (!block || !payload || length != block->payload_length) return false;
    return mesh_storage_crc32((const uint8_t *)payload, length) == block->crc;
}
