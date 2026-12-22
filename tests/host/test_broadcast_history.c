#include "mesh_broadcast_history.h"
#include "mesh_protocol.h"

#include <assert.h>
#include <dirent.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#define STORE_DIR MESH_HISTORY_MOUNT "/meshroom"
#define SEGMENT_FILE STORE_DIR "/broadcasts_00000000.jsonl"

static void reset_store(void)
{
    assert(system("rm -rf " MESH_HISTORY_MOUNT) == 0);
    assert(mkdir(MESH_HISTORY_MOUNT, 0777) == 0);
    assert(mkdir(STORE_DIR, 0777) == 0);
}

static bool add_record(uint32_t id)
{
    mesh_storage_message_t message;
    memset(&message, 0, sizeof message);
    message.msg_id = id;
    strcpy(message.source, "12");
    strcpy(message.destination, "*");
    strcpy(message.kind, "broadcast");
    strcpy(message.direction, "incoming");
    strcpy(message.status, "Received");
    strcpy(message.name, "Mesh");
    snprintf(message.text, sizeof message.text, "broadcast %u", (unsigned)id);
    return mesh_broadcast_add(&message, 1, id, (uint64_t)id * 1000U);
}

static unsigned segment_files(void)
{
    DIR *dir = opendir(STORE_DIR);
    assert(dir);
    unsigned count = 0;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        char tail;
        unsigned index;
        if (sscanf(entry->d_name, "broadcasts_%8x.jsonl%c", &index, &tail) == 1) ++count;
    }
    closedir(dir);
    return count;
}

static void append_torn_line(void)
{
    FILE *file = fopen(SEGMENT_FILE, "ab");
    assert(file);
    assert(fwrite("deadbeef {\"v\":1", 1, 14, file) == 14);
    assert(fclose(file) == 0);
}

/* Fills one batch while the active segment cannot grow past its current size,
 * so the append fails. The batch stays buffered and the same flush succeeds
 * once the limit is lifted. */
static void failed_flush_then_retry(void)
{
    struct stat status;
    assert(stat(SEGMENT_FILE, &status) == 0);
    struct rlimit old;
    assert(getrlimit(RLIMIT_FSIZE, &old) == 0);
    struct rlimit tight = old;
    tight.rlim_cur = (rlim_t)status.st_size + 1;
    assert(signal(SIGXFSZ, SIG_IGN) != SIG_ERR);
    assert(setrlimit(RLIMIT_FSIZE, &tight) == 0);
    assert(add_record(7));
    assert(!mesh_broadcast_flush());
    assert(mesh_broadcast_ready());
    assert(mesh_broadcast_pending() == 1);
    assert(setrlimit(RLIMIT_FSIZE, &old) == 0);
    assert(mesh_broadcast_flush());
    assert(mesh_broadcast_pending() == 0);
}

static void corrupt_last_byte_before_eof(void)
{
    FILE *file = fopen(SEGMENT_FILE, "r+b");
    assert(file);
    assert(fseek(file, 0, SEEK_END) == 0);
    long size = ftell(file);
    assert(size > 8);
    long at = size - 40;
    if (at < 0) at = 0;
    assert(fseek(file, at, SEEK_SET) == 0);
    int byte = fgetc(file);
    assert(byte != EOF && byte != '\n');
    assert(fseek(file, at, SEEK_SET) == 0);
    assert(fputc(byte == 'A' ? 'B' : 'A', file) != EOF);
    assert(fclose(file) == 0);
}

int main(void)
{
    mesh_storage_message_t records[MESH_BROADCAST_KEEP];
    size_t skipped = 0;

    assert(mesh_broadcast_skip(600, MESH_BROADCAST_KEEP) == 100);
    assert(mesh_broadcast_skip(500, MESH_BROADCAST_KEEP) == 0);
    assert(mesh_broadcast_skip(10, MESH_BROADCAST_KEEP) == 0);

    /* Writes reach flash, and reopening recovers them newest-last. */
    reset_store();
    assert(mesh_broadcast_open() == 0);
    assert(segment_files() == 1);   /* open creates the first segment */
    for (uint32_t id = 1; id <= 5; ++id) assert(add_record(id));
    assert(mesh_broadcast_flush());
    assert(segment_files() == 1);
    mesh_broadcast_close();
    assert(mesh_broadcast_open() == 5);
    assert(mesh_broadcast_recover(records, 100, &skipped) == 5);
    assert(skipped == 0 && records[4].msg_id == 5 && records[0].msg_id == 1);

    /* A torn tail is dropped, and the next append stays readable. */
    mesh_broadcast_close();
    append_torn_line();
    assert(mesh_broadcast_open() == 5);
    assert(add_record(6));
    assert(mesh_broadcast_flush());
    assert(mesh_broadcast_recover(records, 100, &skipped) == 6);
    assert(records[5].msg_id == 6);

    /* A corrupt record is skipped without losing the rest. */
    mesh_broadcast_close();
    corrupt_last_byte_before_eof();
    assert(mesh_broadcast_open() >= 0);
    assert(mesh_broadcast_recover(records, 100, &skipped) == 5);
    assert(skipped >= 1);
    mesh_broadcast_close();

    /* A failed append (full file) keeps its batch for the next flush. */
    assert(mesh_broadcast_open() >= 0);
    failed_flush_then_retry();
    assert(mesh_broadcast_recover(records, 100, &skipped) == 6);
    assert(records[5].msg_id == 7);
    mesh_broadcast_close();

    /* Past the cap, the ring drops whole old segments and keeps the newest
     * KEEP records without ever rewriting a full file. */
    reset_store();
    assert(mesh_broadcast_open() == 0);
    for (uint32_t id = 1; id <= 620; ++id) {
        /* The directory becomes read-only at record 533: the roll at 601 cannot
         * delete or create, so the store finishes this segment in place. */
        if (id == 533) assert(chmod(STORE_DIR, 0555) == 0);
        assert(add_record(id));
        assert(mesh_broadcast_flush());
    }
    assert(segment_files() <= MESH_BROADCAST_SEGMENTS);
    mesh_broadcast_close();
    assert(mesh_broadcast_open() == MESH_BROADCAST_KEEP);
    assert(mesh_broadcast_recover(records, MESH_BROADCAST_KEEP, &skipped) == MESH_BROADCAST_KEEP);
    assert(records[0].msg_id == 121 && records[MESH_BROADCAST_KEEP - 1].msg_id == 620);
    assert(chmod(STORE_DIR, 0755) == 0);

    /* With room again the ring rolls and deletes one old segment per roll. */
    for (uint32_t id = 621; id <= 650; ++id) {
        assert(add_record(id));
        assert(mesh_broadcast_flush());
    }
    assert(segment_files() <= MESH_BROADCAST_SEGMENTS);
    mesh_broadcast_close();
    assert(mesh_broadcast_open() == MESH_BROADCAST_KEEP);
    assert(mesh_broadcast_recover(records, MESH_BROADCAST_KEEP, &skipped) == MESH_BROADCAST_KEEP);
    assert(records[0].msg_id == 151 && records[MESH_BROADCAST_KEEP - 1].msg_id == 650);

    /* More valid records than the reader can hold keeps the newest ones. */
    assert(mesh_broadcast_recover(records, 10, &skipped) == 10);
    assert(records[0].msg_id == 641 && records[9].msg_id == 650);
    mesh_broadcast_close();
    mesh_broadcast_clear();
    assert(segment_files() == 0);
    assert(system("rm -rf " MESH_HISTORY_MOUNT) == 0);

    printf("test_broadcast_history: OK\n");
    return 0;
}
