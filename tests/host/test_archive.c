#include <assert.h>
#include <string.h>

#include "mesh_archive.h"

/* Mock backend: a byte array with switchable failure modes, so the writer can be
 * driven through a full card, a dead card and a torn write on the host. */
typedef struct {
    char bytes[4 * (MESH_ARCHIVE_HEADER_MAX + MESH_ARCHIVE_PAYLOAD_MAX)];
    size_t used;
    unsigned calls;
    int fail_from;   /* -1 never; otherwise every call from this one fails */
} mock_t;

static long mock_write(void *ctx, const void *data, size_t length)
{
    mock_t *mock = ctx;
    ++mock->calls;
    if (mock->fail_from >= 0 && (int)mock->calls >= mock->fail_from) return -1;
    if (mock->used + length > sizeof mock->bytes) return -1;   /* card full */
    memcpy(mock->bytes + mock->used, data, length);
    mock->used += length;
    return (long)length;
}

static char record[32];

static void fill(char seed)
{
    memset(record, seed, 20);
    record[20] = '\n';
    record[21] = '\0';
}

int main(void)
{
    mock_t mock = {0};
    mock.fail_from = -1;
    mesh_archive_io_t io = {.write = mock_write, .ctx = &mock};
    mesh_archive_t archive;
    mesh_archive_init(&archive, &io);

    assert(!mesh_archive_pending(&archive));
    assert(!mesh_archive_add(&archive, NULL, 4));
    assert(!mesh_archive_add(&archive, record, 0));

    /* A batch is buffered, not written: four records cost one write. */
    for (char i = 0; i < MESH_ARCHIVE_BATCH_RECORDS; ++i) {
        fill((char)('a' + i));
        assert(mesh_archive_add(&archive, record, 21));
    }
    assert(mock.calls == 0 && mesh_archive_pending(&archive));
    assert(mesh_archive_records(&archive) == MESH_ARCHIVE_BATCH_RECORDS);
    assert(mesh_archive_flush(&archive));
    assert(mock.calls == 1 && !mesh_archive_pending(&archive));
    assert(mesh_archive_flush(&archive));   /* nothing pending is not a failure */
    assert(mock.calls == 1);

    /* The block carries a header over exactly the bytes the records occupy. */
    char *header_end = memchr(mock.bytes, '\n', mock.used);
    assert(header_end);
    mesh_archive_block_t block;
    size_t header_length = (size_t)(header_end - mock.bytes) + 1;
    assert(mesh_archive_read_header(mock.bytes, header_length, &block));
    assert(block.records == MESH_ARCHIVE_BATCH_RECORDS);
    assert(block.payload_length == 4 * 21);
    assert(header_length + block.payload_length == mock.used);
    assert(mesh_archive_verify(&block, mock.bytes + header_length, block.payload_length));

    /* Each record is whole inside the payload, in the order it was added. */
    for (unsigned i = 0; i < MESH_ARCHIVE_BATCH_RECORDS; ++i) {
        const char *expected = mock.bytes + header_length + (size_t)i * 21;
        assert(expected[0] == (char)('a' + i) && expected[20] == '\n');
    }

    /* One flipped byte and the batch fails its checksum as a whole. */
    mock.bytes[header_length + 7] = 'x';
    assert(!mesh_archive_verify(&block, mock.bytes + header_length, block.payload_length));
    /* A short payload is a torn write, reported as a length mismatch. */
    assert(!mesh_archive_verify(&block, mock.bytes + header_length, block.payload_length - 1));

    /* A full batch writes itself, so an add can report the write failure and the
     * data stays buffered for the next flush. */
    mock.used = 0;
    mock.calls = 0;
    for (char i = 0; i < MESH_ARCHIVE_BATCH_RECORDS; ++i) {
        fill((char)('m' + i));
        assert(mesh_archive_add(&archive, record, 21));
    }
    mock.fail_from = 1;
    fill('z');
    assert(!mesh_archive_add(&archive, record, 21));
    assert(archive.failed_writes == 1);
    assert(mesh_archive_pending(&archive));
    assert(mesh_archive_records(&archive) == MESH_ARCHIVE_BATCH_RECORDS);

    mock.fail_from = -1;
    assert(mesh_archive_flush(&archive));
    assert(!mesh_archive_pending(&archive));
    assert(archive.failed_writes == 1);   /* the failed attempt is still counted */

    /* A card that is gone fails the write and keeps the data buffered. */
    mesh_archive_io_t dead = {.write = NULL, .ctx = NULL};
    mesh_archive_t gone;
    mesh_archive_init(&gone, &dead);
    assert(mesh_archive_add(&gone, "line\n", 5));
    assert(!mesh_archive_flush(&gone));
    assert(gone.failed_writes == 1 && mesh_archive_pending(&gone));
    assert(!mesh_archive_add(NULL, "line\n", 5));
    mesh_archive_init(NULL, &io);

    /* A record larger than the ceiling is refused outright. */
    static char big[MESH_ARCHIVE_RECORD_MAX + 1];
    assert(!mesh_archive_add(&archive, big, sizeof big));

    /* Header parsing rejects anything that is not a batch header, so a legacy
     * line in an old file is skipped by the reader instead of misread. */
    mesh_archive_block_t ignored;
    assert(!mesh_archive_read_header("{\"id\":1}\n", 9, &ignored));
    assert(!mesh_archive_read_header("@BLK 4 00000000 0\n", 18, &ignored));
    assert(!mesh_archive_read_header("@BLK 9 00000000 84\n", 19, &ignored));
    assert(!mesh_archive_read_header("@BLK 4 zzzz 84\n", 15, &ignored));
    assert(!mesh_archive_read_header(NULL, 0, &ignored));
    assert(!mesh_archive_read_header("@BLK 4 00000000 84\n", 19, NULL));

    return 0;
}
