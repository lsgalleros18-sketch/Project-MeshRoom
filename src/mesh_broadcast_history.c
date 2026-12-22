#define _POSIX_C_SOURCE 200809L

#include "mesh_broadcast_history.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include "mesh_archive.h"
#include "mesh_history.h"

#define BROADCAST_DIR MESH_HISTORY_MOUNT "/meshroom"
#define BROADCAST_LEGACY BROADCAST_DIR "/broadcasts.jsonl"
#define BROADCAST_TMP BROADCAST_DIR "/broadcasts.tmp"
#define LINE_MAX_BYTES (MESH_STORAGE_RECORD_MAX + 2)
#define SEGMENT_FILES 16

static mesh_archive_t s_archive;
static FILE *s_file;
static uint32_t s_segment;
static unsigned s_segment_records;
static size_t s_records;
static bool s_writable;
static char s_payload[MESH_ARCHIVE_PAYLOAD_MAX];

typedef bool (*scan_record_fn)(void *ctx, const char *line, size_t length,
                               const mesh_storage_message_t *record);

static long write_batch(void *ctx, const void *data, size_t length);

static const mesh_archive_io_t s_io = {.write = write_batch, .ctx = NULL};

size_t mesh_broadcast_skip(size_t valid, size_t keep)
{
    return valid > keep ? valid - keep : 0;
}

static void segment_path(uint32_t segment, char *out, size_t capacity)
{
    snprintf(out, capacity, BROADCAST_DIR "/broadcasts_%08x.jsonl", (unsigned)segment);
}

/* Newest segment wins; bounded so a corrupt directory cannot exhaust the stack. */
static unsigned list_segments(uint32_t *ids, unsigned capacity)
{
    DIR *dir = opendir(BROADCAST_DIR);
    if (!dir) return 0;
    unsigned found = 0;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        unsigned index;
        char tail;
        if (sscanf(entry->d_name, "broadcasts_%8x.jsonl%c", &index, &tail) != 1) continue;
        if (found < capacity) ids[found] = index;
        ++found;
    }
    closedir(dir);
    unsigned kept = found < capacity ? found : capacity;
    for (unsigned i = 1; i < kept; ++i) {
        uint32_t value = ids[i];
        unsigned j = i;
        while (j && ids[j - 1] > value) { ids[j] = ids[j - 1]; --j; }
        ids[j] = value;
    }
    return kept;
}

/* Drops a partial final line, and a batch header left without its payload, so
 * the next append starts on a clean record boundary. */
static bool repair_tail(FILE *file)
{
    if (fseek(file, 0, SEEK_END) != 0) return false;
    long end = ftell(file);
    if (end < 0) return false;
    long marks[2] = {0, 0};
    int found = 0;
    for (long at = end; at > 0 && found < 2;) {
        long chunk = at < 256 ? at : 256;
        char buf[256];
        at -= chunk;
        if (fseek(file, at, SEEK_SET) != 0 || fread(buf, 1, (size_t)chunk, file) != (size_t)chunk) return false;
        for (long i = chunk - 1; i >= 0 && found < 2; --i)
            if (buf[i] == '\n') marks[found++] = at + i + 1;
    }
    long keep = marks[0];
    long last_start = found == 2 ? marks[1] : 0;
    char head[5];
    if (keep > 0 && fseek(file, last_start, SEEK_SET) == 0 &&
        fread(head, 1, sizeof head, file) == sizeof head && !memcmp(head, "@BLK ", 5))
        keep = last_start;
    if (keep != end) {
        if (fflush(file) != 0 || ftruncate(fileno(file), keep) != 0) return false;
    }
    return fseek(file, 0, SEEK_END) == 0;
}

static bool scan_stream(FILE *file, scan_record_fn fn, void *ctx, size_t *valid, size_t *skipped)
{
    char line[LINE_MAX_BYTES];
    size_t good = 0, bad = 0;
    if (fseek(file, 0, SEEK_SET) != 0) return false;
    while (fgets(line, sizeof line, file)) {
        size_t length = strlen(line);
        if (!length) continue;
        if (line[length - 1] != '\n') { ++bad; break; }
        mesh_archive_block_t block;
        if (mesh_archive_read_header(line, length, &block)) {
            if (block.payload_length > sizeof s_payload) { ++bad; break; }
            size_t got = fread(s_payload, 1, block.payload_length, file);
            if (got != block.payload_length || !mesh_archive_verify(&block, s_payload, got)) {
                ++bad;
                if (got != block.payload_length) break;
                continue;
            }
            for (size_t at = 0; at < got;) {
                char *nl = memchr(s_payload + at, '\n', got - at);
                size_t take = nl ? (size_t)(nl - (s_payload + at)) + 1 : got - at;
                if (take > 1) {
                    mesh_storage_message_t record;
                    if (mesh_storage_parse(s_payload + at, take, &record, NULL, NULL, NULL)) {
                        ++good;
                        if (fn && !fn(ctx, s_payload + at, take, &record)) {
                            *valid = good;
                            *skipped = bad;
                            return true;
                        }
                    } else ++bad;
                }
                at += take;
            }
            continue;
        }
        mesh_storage_message_t record;
        if (mesh_storage_parse(line, length, &record, NULL, NULL, NULL)) {
            ++good;
            if (fn && !fn(ctx, line, length, &record)) {
                *valid = good;
                *skipped = bad;
                return true;
            }
        } else ++bad;
    }
    *valid = good;
    *skipped = bad;
    return true;
}

static unsigned batch_records(const void *data, size_t length)
{
    if (length < 6 || memcmp(data, "@BLK ", 5) != 0) return 1;
    char head[24];
    size_t take = length < sizeof head - 1 ? length : sizeof head - 1;
    memcpy(head, data, take);
    head[take] = 0;
    unsigned count = 0;
    if (sscanf(head + 5, "%u", &count) != 1 || count == 0) return 1;
    return count;
}

static bool start_segment(uint32_t segment)
{
    char path[96];
    segment_path(segment, path, sizeof path);
    s_file = fopen(path, "wb");
    if (!s_file) return false;
    s_segment = segment;
    s_segment_records = 0;
    return true;
}

/* Moves to a fresh file after deleting the oldest one. False leaves the current
 * file open for appending (a read-only directory must not stop the store). */
static bool roll_segment(void)
{
    uint32_t ids[SEGMENT_FILES];
    unsigned count = list_segments(ids, SEGMENT_FILES);
    char path[96];
    if (count >= MESH_BROADCAST_SEGMENTS) {
        segment_path(ids[0], path, sizeof path);
        if (remove(path) != 0 && errno != ENOENT) return false;
    }
    if (s_file) { fflush(s_file); fsync(fileno(s_file)); fclose(s_file); s_file = NULL; }
    uint32_t next = count ? ids[count - 1] + 1 : 0;
    if (!start_segment(next)) {
        segment_path(s_segment, path, sizeof path);
        s_file = fopen(path, "ab+");
        return false;
    }
    return true;
}

/* Scans every segment oldest-first and totals the valid records. A segment that
 * cannot be repaired or read is removed rather than blocking the store. */
static bool scan_segments(size_t *total, size_t *skipped)
{
    uint32_t ids[SEGMENT_FILES];
    unsigned count = list_segments(ids, SEGMENT_FILES);
    if (count > SEGMENT_FILES) count = SEGMENT_FILES;
    *total = 0;
    if (skipped) *skipped = 0;
    for (unsigned i = 0; i < count; ++i) {
        char path[96];
        segment_path(ids[i], path, sizeof path);
        FILE *file = fopen(path, "r+b");
        if (!file) { remove(path); continue; }
        size_t valid = 0, bad = 0;
        bool ok = repair_tail(file) && scan_stream(file, NULL, NULL, &valid, &bad);
        fclose(file);
        if (!ok) { remove(path); continue; }
        *total += valid;
        if (skipped) *skipped += bad;
    }
    return true;
}

/* Records created before the ring lived in one file. */
static void migrate_legacy(void)
{
    uint32_t ids[SEGMENT_FILES];
    if (list_segments(ids, SEGMENT_FILES)) return;
    if (access(BROADCAST_LEGACY, F_OK) != 0) return;
    char path[96];
    segment_path(0, path, sizeof path);
    (void)rename(BROADCAST_LEGACY, path);
}

int mesh_broadcast_open(void)
{
    mesh_broadcast_close();
    if (mkdir(BROADCAST_DIR, 0775) != 0 && errno != EEXIST) return -1;
    remove(BROADCAST_TMP);
    mesh_archive_init(&s_archive, &s_io);
    migrate_legacy();

    size_t total = 0, skipped = 0;
    if (!scan_segments(&total, &skipped)) return -1;
    uint32_t ids[SEGMENT_FILES];
    unsigned count = list_segments(ids, SEGMENT_FILES);
    if (!count) {
        if (!start_segment(0)) return -1;
    } else {
        uint32_t active = ids[count - 1];
        char path[96];
        segment_path(active, path, sizeof path);
        s_file = fopen(path, "ab+");
        if (!s_file) return -1;
        s_segment = active;
        size_t valid = 0, bad = 0;
        if (!repair_tail(s_file) || !scan_stream(s_file, NULL, NULL, &valid, &bad)) {
            fclose(s_file); s_file = NULL; return -1;
        }
        s_segment_records = (unsigned)valid;
        /* Finish a segment that a read-only directory left over cap. */
        if (s_segment_records >= MESH_BROADCAST_SEGMENT_RECORDS && count > 0)
            (void)roll_segment();
    }
    s_records = total;
    s_writable = true;
    return (int)(s_records > MESH_BROADCAST_KEEP ? MESH_BROADCAST_KEEP : s_records);
}

bool mesh_broadcast_ready(void) { return s_writable; }

unsigned mesh_broadcast_pending(void) { return mesh_archive_records(&s_archive); }

bool mesh_broadcast_add(const mesh_storage_message_t *message, uint32_t boot_id,
                        uint32_t seq, uint64_t t_us)
{
    char record[MESH_STORAGE_RECORD_MAX];
    size_t length = 0;
    if (!s_writable) return false;
    if (!mesh_storage_serialize(message, boot_id, seq, t_us, record, sizeof record, &length)) return false;
    return mesh_archive_add(&s_archive, record, length);
}

bool mesh_broadcast_flush(void)
{
    unsigned records = mesh_archive_records(&s_archive);
    if (!records || !s_writable) return true;
    if (!mesh_archive_flush(&s_archive)) return false;
    s_records += records;
    return true;
}

typedef struct {
    mesh_storage_message_t *out;
    size_t capacity, count;
} recover_ctx_t;

static bool keep_record(void *ctx, const char *line, size_t length, const mesh_storage_message_t *record)
{
    (void)line;
    (void)length;
    recover_ctx_t *recover = ctx;
    if (recover->count < recover->capacity) recover->out[recover->count++] = *record;
    else {
        memmove(recover->out, recover->out + 1, (recover->capacity - 1) * sizeof recover->out[0]);
        recover->out[recover->capacity - 1] = *record;
    }
    return true;
}

size_t mesh_broadcast_recover(mesh_storage_message_t *out, size_t capacity, size_t *skipped)
{
    if (skipped) *skipped = 0;
    if (!out || !capacity) return 0;
    uint32_t ids[SEGMENT_FILES];
    unsigned count = list_segments(ids, SEGMENT_FILES);
    if (count > SEGMENT_FILES) count = SEGMENT_FILES;
    recover_ctx_t recover = {.out = out, .capacity = capacity};
    size_t bad_total = 0;
    bool ok = true;
    for (unsigned i = 0; i < count; ++i) {
        char path[96];
        segment_path(ids[i], path, sizeof path);
        FILE *file = fopen(path, "rb");
        if (!file) continue;
        size_t valid = 0, bad = 0;
        if (!scan_stream(file, keep_record, &recover, &valid, &bad)) ok = false;
        bad_total += bad;
        fclose(file);
    }
    if (skipped) *skipped = bad_total;
    return ok ? recover.count : 0;
}

static long write_batch(void *ctx, const void *data, size_t length)
{
    (void)ctx;
    if (!s_writable) return -1;
    unsigned records = batch_records(data, length);
    if (!s_file) {
        /* A failed write closed the file; reopen that segment, do not truncate it. */
        char path[96];
        segment_path(s_segment, path, sizeof path);
        s_file = fopen(path, "ab+");
        if (!s_file) return -1;   /* never truncate a segment to recover it */
        {
            size_t valid = 0, bad = 0;
            if (!repair_tail(s_file) || !scan_stream(s_file, NULL, NULL, &valid, &bad)) {
                fclose(s_file); s_file = NULL; return -1;
            }
            s_segment_records = (unsigned)valid;
        }
    }
    if (s_segment_records > 0 &&
        s_segment_records + records > MESH_BROADCAST_SEGMENT_RECORDS)
        (void)roll_segment();
    if (!s_file) return -1;
    struct statvfs info;
    if (statvfs(MESH_HISTORY_MOUNT, &info) == 0 &&
        (uint64_t)info.f_bavail * info.f_frsize < (uint64_t)length + 512U) return -1;
    if (fwrite(data, 1, length, s_file) != length || fflush(s_file) != 0 || fsync(fileno(s_file)) != 0) {
        fclose(s_file);   /* reopening repairs any torn tail */
        s_file = NULL;
        return -1;
    }
    s_segment_records += records;
    return (long)length;
}

void mesh_broadcast_close(void)
{
    if (s_file) {
        fflush(s_file);
        fsync(fileno(s_file));
        fclose(s_file);
        s_file = NULL;
    }
    s_writable = false;
    s_segment_records = 0;
    s_records = 0;
}

bool mesh_broadcast_clear(void)
{
    mesh_broadcast_close();
    bool ok = true;
    DIR *dir = opendir(BROADCAST_DIR);
    if (!dir && errno != ENOENT) return false;
    if (dir) {
        struct dirent *entry;
        errno = 0;
        while ((entry = readdir(dir)) != NULL) {
            unsigned id;
            char tail;
            if (sscanf(entry->d_name, "broadcasts_%8x.jsonl%c", &id, &tail) != 1) continue;
            char path[96];
            segment_path(id, path, sizeof path);
            if (remove(path) != 0 && errno != ENOENT) ok = false;
        }
        if (errno != 0) ok = false;
        if (closedir(dir) != 0) ok = false;
    }
    if (remove(BROADCAST_LEGACY) != 0 && errno != ENOENT) ok = false;
    if (remove(BROADCAST_TMP) != 0 && errno != ENOENT) ok = false;
    return ok;
}
