#include "mesh_storage.h"
#include "mesh_display.h"
#include "mesh_archive.h"
#include "mesh_history.h"
#include "mesh_broadcast_history.h"
#include "mesh_sdtest_core.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "driver/sdspi_host.h"
#include "driver/spi_common.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "mesh_protocol.h"
#include "sdmmc_cmd.h"
#include "ff.h"
#include "diskio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#define MOUNT_POINT "/sdcard"
#define MESSAGE_DIR MOUNT_POINT "/meshroom/messages"
#define DIAG_DIR MOUNT_POINT "/meshroom/logs"
#define GAP_MARKER MOUNT_POINT "/meshroom/persistence_gap"
#define MESSAGE_QUEUE_DEPTH 16
#define DIAG_QUEUE_DEPTH 16
#define RECOVERY_QUEUE_DEPTH 8
#define SEGMENT_BYTES (256U * 1024U)
#define MESSAGE_SEGMENTS 8
#define DIAG_SEGMENTS 4
#define STORAGE_STACK_BYTES 9216
#define RECOVERY_MAX_RECORDS 100
#define RECOVERY_MAX_BYTES (MESSAGE_SEGMENTS * SEGMENT_BYTES)
#define SD_RETRIES 3
#define SD_SPI_HOST SPI3_HOST
#define SD_CS_GPIO GPIO_NUM_47
#define SD_SCK_GPIO GPIO_NUM_4
#define SD_MOSI_GPIO GPIO_NUM_5
#define SD_MISO_GPIO GPIO_NUM_17
#define SD_SPI_CLOCK_KHZ 400
#define SD_TEST_DIR MOUNT_POINT "/meshroom/selftest"
#define SD_TEST_FILE SD_TEST_DIR "/selftest.tmp"
#define SD_TEST_OP_CREATE SD_TEST_DIR "/create.tmp"
#define SD_TEST_OP_APPEND SD_TEST_DIR "/append.tmp"
#define SD_TEST_OP_RENAMED SD_TEST_DIR "/renamed.tmp"
#define SD_TEST_SEED 0x4d657368U
#define SD_TEST_QUICK_BYTES (64U * 1024U)
#define SD_TEST_FULL_BYTES (1024U * 1024U)
#define SD_TEST_SPACE_MARGIN (64U * 1024U)
#define SD_TEST_MAX_QUICK_MS 10000U
#define SD_TEST_MAX_FULL_MS 30000U
#define SD_TEST_COOLDOWN_US 10000000ULL
#define SD_TEST_SLOW_KBPS 50U

static const char *TAG = "mesh_storage";
static const char *const s_test_files[] = {SD_TEST_FILE, SD_TEST_OP_CREATE, SD_TEST_OP_APPEND, SD_TEST_OP_RENAMED};
typedef enum { EVENT_MESSAGE, EVENT_DIAG, EVENT_FLUSH, EVENT_CLEAR_GAP, EVENT_TEST, EVENT_FACTORY_RESET, EVENT_STOP } event_type_t;
typedef struct {
    event_type_t type;
    mesh_storage_message_t message;
    mesh_storage_diag_t diag;
    TaskHandle_t waiter;
    uint32_t gap_drop_snapshot, error_snapshot;
    uint32_t test_id;
    mesh_storage_test_mode_t test_mode;
} storage_event_t;
static QueueHandle_t s_messages, s_diagnostics, s_recovered;
static TaskHandle_t s_task;
static portMUX_TYPE s_status_mux = portMUX_INITIALIZER_UNLOCKED;
static mesh_storage_status_t s_status;
static mesh_storage_diag_t s_recent_diags[24];
static size_t s_recent_diag_next, s_recent_diag_count;
static uint32_t s_boot_id, s_sequence;
static sdmmc_card_t *s_card;
static FILE *s_message_file, *s_diag_file;
static uint32_t s_message_segment, s_diag_segment;
static bool s_initialized;
static bool s_writes_disabled,s_gap_marker_written;
static const mesh_history_t *s_history;
static bool s_history_mounted;
static bool s_last_flush_ok;
static mesh_storage_test_status_t s_test_status;
static bool s_recovery_in_progress;
static uint64_t s_test_last_finished_us;
static esp_err_t s_factory_clear_result;
static struct {
    bool active, probe, skip_writes, write_failed, cleanup_failed, timed_out;
    uint32_t id, total_bytes, offset, mismatches, fileops_index, cleanup_index;
    uint64_t started_us, write_started_us, read_started_us, fileops_started_us;
    size_t first_mismatch;
    uint8_t *buffer;
    FILE *file;
    int phase;
} s_test;
static mesh_archive_t s_message_archive;
static mesh_storage_message_t s_recovery[RECOVERY_MAX_RECORDS];
/* One batch's worth of records, read back before its checksum is checked. */
static char s_recovery_payload[MESH_ARCHIVE_PAYLOAD_MAX];
static bool s_recovery_acked[RECOVERY_MAX_RECORDS];
static size_t s_recovery_count;
static uint32_t s_recovery_pending;
static void recover_messages(void);
static void persist_message(const mesh_storage_message_t *message, bool sd_ok);
static void mark_unavailable_event(void);
static esp_err_t mount_card(bool production);
static void storage_test_slice(void);
static esp_err_t factory_clear_files(void);

static esp_err_t release_sd_bus(void)
{
#if MESH_DEBUG_DISPLAY
    /* Keep the shared bus alive for the debug display. */
    return ESP_OK;
#else
    esp_err_t err = spi_bus_free(SD_SPI_HOST);
    esp_err_t reset_err = gpio_reset_pin(SD_CS_GPIO);
    return err != ESP_OK ? err : reset_err;
#endif
}

static void process_message_event(const mesh_storage_message_t *message,bool mounted)
{
    portENTER_CRITICAL(&s_status_mux);++s_status.inflight_events;portEXIT_CRITICAL(&s_status_mux);
    bool sd_ok = mounted && !s_writes_disabled;
    bool broadcast = message && strcmp(message->kind, "broadcast") == 0;
    if (sd_ok || (broadcast && mesh_broadcast_ready())) persist_message(message, sd_ok);
    else {
      /* During recovery, queue the event instead of dropping it. */
      if(!s_recovery_in_progress) mark_unavailable_event();
    }
    portENTER_CRITICAL(&s_status_mux);if(s_status.inflight_events)--s_status.inflight_events;portEXIT_CRITICAL(&s_status_mux);
}

static bool appendf(char *out, size_t cap, size_t *used, const char *fmt, ...)
{
    if (*used >= cap) return false;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(out + *used, cap - *used, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= cap - *used) return false;
    *used += (size_t)n;
    return true;
}

static bool append_json_string(char *out, size_t cap, size_t *used, const char *s)
{
    if (!s || !appendf(out, cap, used, "\"")) return false;
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
        if (*p == '"' || *p == '\\') {
            if (!appendf(out, cap, used, "\\%c", *p)) return false;
        } else if (*p < 0x20) {
            if (!appendf(out, cap, used, "\\u%04x", (unsigned)*p)) return false;
        } else if (!appendf(out, cap, used, "%c", *p)) return false;
    }
    return appendf(out, cap, used, "\"");
}

static void set_state(const char *state, bool mounted, bool writable)
{
    portENTER_CRITICAL(&s_status_mux);
    snprintf(s_status.state, sizeof(s_status.state), "%s", state);
    s_status.mounted = mounted;
    s_status.writable = writable;
    portEXIT_CRITICAL(&s_status_mux);
}

static void mark_failure(void)
{
    portENTER_CRITICAL(&s_status_mux);
    ++s_status.write_errors;
    s_status.persistence_gap = true;
    s_status.writable = false;
    s_status.failed_events++;
    snprintf(s_status.state, sizeof(s_status.state), "degraded");
    s_writes_disabled = true;
    portEXIT_CRITICAL(&s_status_mux);
}

static void mark_unavailable_event(void)
{
    portENTER_CRITICAL(&s_status_mux);s_status.persistence_gap=true;++s_status.failed_events;portEXIT_CRITICAL(&s_status_mux);
}

static void update_free_space(void)
{
    DWORD free_clusters = 0;
    FATFS *fs = NULL;
    uint64_t free_bytes = 0;
    if (f_getfree("0:", &free_clusters, &fs) == FR_OK && fs) {
        uint64_t cluster_bytes = (uint64_t)fs->csize * (s_card ? s_card->csd.sector_size : 512U);
        free_bytes = (uint64_t)free_clusters * cluster_bytes;
    }
    portENTER_CRITICAL(&s_status_mux);
    s_status.free_bytes = free_bytes;
    portEXIT_CRITICAL(&s_status_mux);
}

static bool make_directories(void)
{
    return (mkdir(MOUNT_POINT "/meshroom", 0775) == 0 || errno == EEXIST) &&
           (mkdir(MESSAGE_DIR, 0775) == 0 || errno == EEXIST) &&
           (mkdir(DIAG_DIR, 0775) == 0 || errno == EEXIST);
}

/* `count` is the true number of files; only the first MESSAGE_SEGMENTS fit in
 * `indexes`. A full set is normal (the roll always keeps exactly `limit`), so
 * the caller decides what too many means. */
static bool list_segments(const char *dir,const char *prefix,uint32_t indexes[MESSAGE_SEGMENTS],unsigned *count)
{
    char pattern[32];snprintf(pattern,sizeof(pattern),"%s_%%8x.jsonl%%c",prefix);
    DIR *d=opendir(dir);struct dirent *entry;unsigned found=0,stored=0,visited=0;
    if(!d)return false;
    while ((entry = readdir(d)) != NULL) {
        if(++visited>64){closedir(d);return false;}
        unsigned index; char tail;
        if (sscanf(entry->d_name, pattern, &index, &tail) == 1) {
            if(stored<MESSAGE_SEGMENTS)indexes[stored++]=index;
            ++found;
        }
    }
    closedir(d);
    for(unsigned i=1;i<stored;++i){uint32_t x=indexes[i];unsigned j=i;while(j&&indexes[j-1]>x){indexes[j]=indexes[j-1];--j;}indexes[j]=x;}
    *count=found;return true;
}

static uint32_t newest_segment(const char *dir, const char *prefix, unsigned limit, unsigned *count, uint32_t *oldest)
{
    uint32_t indexes[MESSAGE_SEGMENTS];unsigned found=0;
    if(!list_segments(dir,prefix,indexes,&found)){if(count)*count=limit+1;if(oldest)*oldest=0;return 0;}
    unsigned have=found<MESSAGE_SEGMENTS?found:MESSAGE_SEGMENTS;
    if(count)*count=found;
    if(oldest)*oldest=have?indexes[0]:0;
    return have?indexes[have-1]:0;
}

static bool same_stored_message(const mesh_storage_message_t *a,const mesh_storage_message_t *b)
{
    return a->record_boot_id==b->record_boot_id&&a->msg_id==b->msg_id&&
        !strcmp(a->source,b->source)&&!strcmp(a->destination,b->destination)&&!strcmp(a->direction,b->direction);
}

/* Keeps one parsed record, replacing an earlier copy of the same message so an
 * overlapping re-read cannot double-count it. */
static void recover_append(const mesh_storage_message_t *record, size_t *stored, uint32_t *skipped)
{
    size_t slot = *stored;
    for (size_t i = 0; i < *stored; ++i) if (same_stored_message(&s_recovery[i], record)) { slot = i; break; }
    if (slot == *stored) {
        if (*stored == RECOVERY_MAX_RECORDS) { memmove(s_recovery, s_recovery + 1, (RECOVERY_MAX_RECORDS - 1) * sizeof(s_recovery[0])); --*stored; ++*skipped; }
        slot = (*stored)++;
    }
    s_recovery[slot] = *record;
}

static void recover_line(const char *line, size_t length, size_t *stored, uint32_t *skipped)
{
    mesh_storage_message_t record;uint32_t record_boot,seq;uint64_t time_us;
    if(!mesh_storage_parse(line,length,&record,&record_boot,&seq,&time_us)){++*skipped;return;}
    record.record_boot_id=record_boot;
    (void)seq;(void)time_us;
    recover_append(&record,stored,skipped);
}

static void recover_messages(void)
{
    uint32_t indexes[MESSAGE_SEGMENTS];unsigned count=0;
    if(!list_segments(MESSAGE_DIR,"msg",indexes,&count)){portENTER_CRITICAL(&s_status_mux);s_status.recovered_skipped=1;portEXIT_CRITICAL(&s_status_mux);return;}
    if(count>MESSAGE_SEGMENTS)count=MESSAGE_SEGMENTS;
    size_t stored=0,bytes=0;uint32_t skipped=0;
    for(unsigned segment_i=0;segment_i<count&&bytes<RECOVERY_MAX_BYTES;++segment_i){uint32_t segment=indexes[segment_i];
        char path[96],line[MESH_STORAGE_RECORD_MAX+2];snprintf(path,sizeof(path),"%s/msg_%08x.jsonl",MESSAGE_DIR,(unsigned)segment);
        FILE *file=fopen(path,"rb");if(!file)continue;
        while(bytes<RECOVERY_MAX_BYTES&&fgets(line,sizeof(line),file)){
            size_t length=strlen(line);bytes+=length;
            if(!length)continue;
            if(line[length-1]!='\n'){
                int c;while((c=fgetc(file))!=EOF&&c!='\n')++bytes;
                ++skipped;continue;
            }
            mesh_archive_block_t block;
            if(mesh_archive_read_header(line,length,&block)){
                /* A batch is one write, so it is checked as a whole: a torn one
                 * is reported once instead of as a run of bad records. */
                if(block.payload_length>sizeof(s_recovery_payload)){++skipped;break;}
                size_t got=fread(s_recovery_payload,1,block.payload_length,file);bytes+=got;
                if(got!=block.payload_length||!mesh_archive_verify(&block,s_recovery_payload,got)){
                    ++skipped;
                    if(got!=block.payload_length)break;   /* truncated: nothing follows */
                    continue;
                }
                for(size_t at=0;at<got;){
                    char *nl=memchr(s_recovery_payload+at,'\n',got-at);
                    size_t take=nl?(size_t)(nl-(s_recovery_payload+at))+1:got-at;
                    if(take>1)recover_line(s_recovery_payload+at,take,&stored,&skipped);
                    at+=take;
                }
                continue;
            }
            /* If the line starts with @BLK the batch header was torn; count as one
     * skipped so the drawer can distinguish a lost batch from a bad line. */
    if(strncmp(line, "@BLK ", 5) == 0){
        ++skipped;
    } else {
        recover_line(line,length,&stored,&skipped);
    }
        }
        fclose(file);
    }
    s_recovery_count=stored;
    memset(s_recovery_acked,0,sizeof(s_recovery_acked));
    portENTER_CRITICAL(&s_status_mux);s_recovery_pending=(uint32_t)stored;portEXIT_CRITICAL(&s_status_mux);
    portENTER_CRITICAL(&s_status_mux);s_status.recovered_count=(uint32_t)stored;s_status.recovered_skipped=skipped;portEXIT_CRITICAL(&s_status_mux);
    for(size_t i=0;i<stored;++i){
        while(xQueueSend(s_recovered,&s_recovery[i],0)!=pdTRUE){
            storage_event_t event;
            if(xQueueReceive(s_messages,&event,0)==pdTRUE){
                if(event.type==EVENT_MESSAGE)process_message_event(&event.message,true);
                else if(event.type==EVENT_STOP)return;
                else if(event.type==EVENT_FLUSH&&event.waiter)xTaskNotifyGive(event.waiter);
            } else vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
}

/* The same message recorded in both stores has one identity. The flash ring
 * does not keep the SD record's boot id, so compare the message fields. */
static bool same_message_fields(const mesh_storage_message_t *a, const mesh_storage_message_t *b)
{
    return a->msg_id == b->msg_id && !strcmp(a->source, b->source) &&
           !strcmp(a->destination, b->destination) && !strcmp(a->direction, b->direction) &&
           !strcmp(a->name, b->name) && !strcmp(a->text, b->text);
}

/* Adds broadcasts from the LittleFS ring that the SD recovery did not already
 * provide, so flash history survives a restart without an SD card. */
static void recover_flash_broadcasts(void)
{
    if (!mesh_broadcast_ready()) return;
    size_t cap = RECOVERY_MAX_RECORDS;
    mesh_storage_message_t *records = heap_caps_malloc(cap * sizeof *records, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!records) {
        cap = 8;
        records = heap_caps_malloc(cap * sizeof *records, MALLOC_CAP_8BIT);
    }
    if (!records) return;
    size_t skipped = 0;
    size_t got = mesh_broadcast_recover(records, cap, &skipped);
    size_t stored = s_recovery_count;
    size_t added = 0;
    for (size_t i = 0; i < got; ++i) {
        bool duplicate = false;
        for (size_t j = 0; j < stored; ++j)
            if (same_message_fields(&s_recovery[j], &records[i])) { duplicate = true; break; }
        if (duplicate) continue;
        if (stored >= RECOVERY_MAX_RECORDS) {
            memmove(s_recovery, s_recovery + 1, (RECOVERY_MAX_RECORDS - 1) * sizeof s_recovery[0]);
            memmove(s_recovery_acked, s_recovery_acked + 1, (RECOVERY_MAX_RECORDS - 1) * sizeof s_recovery_acked[0]);
            --stored;
            ++skipped;
        }
        s_recovery[stored] = records[i];
        s_recovery_acked[stored] = false;
        while (xQueueSend(s_recovered, &s_recovery[stored], 0) != pdTRUE) {
            storage_event_t event;
            if (xQueueReceive(s_messages, &event, 0) == pdTRUE) {
                if (event.type == EVENT_MESSAGE) process_message_event(&event.message, s_card != NULL && !s_writes_disabled);
                else if (event.type == EVENT_STOP) { free(records); s_recovery_count = stored; return; }
                else if (event.type == EVENT_FLUSH && event.waiter) xTaskNotifyGive(event.waiter);
            } else vTaskDelay(pdMS_TO_TICKS(10));
        }
        ++stored;
        ++added;
    }
    free(records);
    s_recovery_count = stored;
    portENTER_CRITICAL(&s_status_mux);
    s_recovery_pending += (uint32_t)added;
    s_status.recovered_count = (uint32_t)stored;
    s_status.recovered_skipped += (uint32_t)skipped;
    portEXIT_CRITICAL(&s_status_mux);
}

static esp_err_t remove_flat_files(const char *directory)
{
    DIR *dir = opendir(directory);
    if (!dir) return errno == ENOENT ? ESP_OK : ESP_FAIL;
    bool failed = false;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        if (!mesh_storage_reset_entry_valid(entry->d_name)) { failed = true; continue; }
        char path[128];
        int n = snprintf(path, sizeof(path), "%s/%s", directory, entry->d_name);
        if (n < 0 || (size_t)n >= sizeof(path)) { failed = true; continue; }
        struct stat st;
        if (stat(path, &st) != 0) { if (errno != ENOENT) failed = true; continue; }
        if (!S_ISREG(st.st_mode) || (remove(path) != 0 && errno != ENOENT)) failed = true;
    }
    if (closedir(dir) != 0) failed = true;
    return failed ? ESP_FAIL : ESP_OK;
}

static esp_err_t factory_clear_files(void)
{
    if (!s_card && !s_history_mounted) return ESP_ERR_NOT_SUPPORTED;
#if MESH_DEBUG_DISPLAY
    SemaphoreHandle_t _spi_m = mesh_display_spi_mutex();
    if (_spi_m) xSemaphoreTake(_spi_m, portMAX_DELAY);
#endif
    esp_err_t err = ESP_OK;
    if (s_card) {
        if (s_message_file) { fclose(s_message_file); s_message_file = NULL; }
        if (s_diag_file) { fclose(s_diag_file); s_diag_file = NULL; }
        err = remove_flat_files(MESSAGE_DIR);
        if (remove_flat_files(DIAG_DIR) != ESP_OK) err = ESP_FAIL;
        if (remove(GAP_MARKER) != 0 && errno != ENOENT) err = ESP_FAIL;
        for (size_t i = 0; i < sizeof(s_test_files) / sizeof(s_test_files[0]); ++i)
            if (remove(s_test_files[i]) != 0 && errno != ENOENT) err = ESP_FAIL;
    }
    if (s_history_mounted && !mesh_broadcast_clear()) err = ESP_FAIL;
#if MESH_DEBUG_DISPLAY
    if (_spi_m) xSemaphoreGive(_spi_m);
#endif
    return err;
}

static esp_err_t mount_card(bool production)
{
#if MESH_DEBUG_DISPLAY
    SemaphoreHandle_t _spi_m = mesh_display_spi_mutex();
    if (_spi_m) xSemaphoreTake(_spi_m, portMAX_DELAY);
#endif
    spi_bus_config_t bus = { .mosi_io_num=SD_MOSI_GPIO, .miso_io_num=SD_MISO_GPIO,
        .sclk_io_num=SD_SCK_GPIO, .quadwp_io_num=-1, .quadhd_io_num=-1, .max_transfer_sz=4096 };
    esp_err_t err = spi_bus_initialize(SD_SPI_HOST, &bus, SPI_DMA_CH_AUTO);
    if (err == ESP_ERR_INVALID_STATE) err = ESP_OK; /* bus already init (e.g. debug display) */
    if (err != ESP_OK) { 
#if MESH_DEBUG_DISPLAY
        if (_spi_m) xSemaphoreGive(_spi_m);
#endif
        return err; 
    }
    sdmmc_host_t host = SDSPI_HOST_DEFAULT(); host.slot = SD_SPI_HOST; host.max_freq_khz = SD_SPI_CLOCK_KHZ;
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT(); slot.host_id = SD_SPI_HOST; slot.gpio_cs = SD_CS_GPIO;
    esp_vfs_fat_mount_config_t mount = { .format_if_mount_failed=false, .max_files=4, .allocation_unit_size=16*1024 };
    err = esp_vfs_fat_sdspi_mount(MOUNT_POINT, &host, &slot, &mount, &s_card);
    if (err != ESP_OK) {
        esp_err_t cleanup_err = release_sd_bus();
        if (cleanup_err != ESP_OK) ESP_LOGW(TAG, "SD mount cleanup failed: %s", esp_err_to_name(cleanup_err));
#if MESH_DEBUG_DISPLAY
        if (_spi_m) xSemaphoreGive(_spi_m);
#endif
        return err;
    }
    if (!production) {
#if MESH_DEBUG_DISPLAY
        if (_spi_m) xSemaphoreGive(_spi_m);
#endif
        return ESP_OK;
    }
    if (!make_directories()) { esp_vfs_fat_sdcard_unmount(MOUNT_POINT,s_card);s_card=NULL;(void)release_sd_bus();
#if MESH_DEBUG_DISPLAY
        if (_spi_m) xSemaphoreGive(_spi_m);
#endif
        return ESP_FAIL; }
    unsigned message_count=0,diag_count=0;
    s_message_segment = newest_segment(MESSAGE_DIR, "msg", MESSAGE_SEGMENTS, &message_count, NULL);
    s_diag_segment = newest_segment(DIAG_DIR, "diag", DIAG_SEGMENTS, &diag_count, NULL);
    if(message_count>MESSAGE_SEGMENTS||diag_count>DIAG_SEGMENTS){s_writes_disabled=true;set_state("degraded",true,false);update_free_space();
#if MESH_DEBUG_DISPLAY
        if (_spi_m) xSemaphoreGive(_spi_m);
#endif
        return ESP_OK;}
    portENTER_CRITICAL(&s_status_mux); s_recovery_in_progress=true; portEXIT_CRITICAL(&s_status_mux);
    recover_messages();
    portENTER_CRITICAL(&s_status_mux); s_recovery_in_progress=false; portEXIT_CRITICAL(&s_status_mux);
    struct stat marker;if(stat(GAP_MARKER,&marker)==0){portENTER_CRITICAL(&s_status_mux);s_status.persistence_gap=true;portEXIT_CRITICAL(&s_status_mux);s_gap_marker_written=true;}
    set_state("mounted", true, true); update_free_space();
#if MESH_DEBUG_DISPLAY
    if (_spi_m) xSemaphoreGive(_spi_m);
#endif
    return ESP_OK;
}

static bool open_append(FILE **file, const char *dir, const char *prefix, uint32_t *segment, unsigned limit)
{
    char path[96];
    if (*file) { if (ftell(*file) < (long)SEGMENT_BYTES) return true; fflush(*file); fsync(fileno(*file)); fclose(*file); *file = NULL; }
    unsigned count = 0;uint32_t oldest=0;
    uint32_t newest = newest_segment(dir, prefix, limit, &count, &oldest);
    if(count>limit)return false;
    /* During recovery, allow one extra segment to be opened so messages
     * arriving during replay are not lost. */
    unsigned effective_limit = s_recovery_in_progress ? limit + 1 : limit;
    if(count>=effective_limit)return false;
    uint32_t target = count ? newest : 0;
    snprintf(path, sizeof(path), "%s/%s_%08x.jsonl", dir, prefix, (unsigned)target);
    *file = fopen(path, "ab+");
    if (!*file) return false;
    if (fseek(*file, 0, SEEK_END) != 0) {
        fclose(*file);
        *file = NULL;
        return false;
    }
    long size = ftell(*file);
    if (size >= (long)SEGMENT_BYTES) {
        fclose(*file); *file = NULL;
        if(newest==UINT32_MAX)return false;
        target = newest + 1U;
        if (count >= effective_limit) {
            uint32_t pending;portENTER_CRITICAL(&s_status_mux);pending=s_recovery_pending;portEXIT_CRITICAL(&s_status_mux);
            if(pending)return false;
            snprintf(path, sizeof(path), "%s/%s_%08x.jsonl", dir, prefix, (unsigned)oldest);
            if (remove(path) != 0 && errno != ENOENT) return false;
        }
        snprintf(path, sizeof(path), "%s/%s_%08x.jsonl", dir, prefix, (unsigned)target);
        *file = fopen(path, "wb");
        if (!*file) return false;
    }
    *segment = target;
    return true;
}

static bool durable_write(FILE **file, const char *dir, const char *prefix, uint32_t *segment,
                          unsigned limit, const char *line, size_t length)
{
#if MESH_DEBUG_DISPLAY
    SemaphoreHandle_t _spi_m = mesh_display_spi_mutex();
    if (_spi_m) xSemaphoreTake(_spi_m, portMAX_DELAY);
#endif
    if(s_writes_disabled){
#if MESH_DEBUG_DISPLAY
        if (_spi_m) xSemaphoreGive(_spi_m);
#endif
        return false;
    }
    if (!open_append(file, dir, prefix, segment, limit)) {
#if MESH_DEBUG_DISPLAY
        if (_spi_m) xSemaphoreGive(_spi_m);
#endif
        return false;
    }
    update_free_space();
    uint64_t free_bytes;portENTER_CRITICAL(&s_status_mux);free_bytes=s_status.free_bytes;portEXIT_CRITICAL(&s_status_mux);
    if(free_bytes<length+512){
#if MESH_DEBUG_DISPLAY
        if (_spi_m) xSemaphoreGive(_spi_m);
#endif
        return false;
    }
    if (fwrite(line, 1, length, *file) != length || fflush(*file) != 0 || fsync(fileno(*file)) != 0) {
#if MESH_DEBUG_DISPLAY
        if (_spi_m) xSemaphoreGive(_spi_m);
#endif
        return false;
    }
    update_free_space();
#if MESH_DEBUG_DISPLAY
    if (_spi_m) xSemaphoreGive(_spi_m);
#endif
    return true;
}

/* One batch behind the archive's back: the io hook is the only thing that
 * touches the file, so batching never has to know about segments or free space. */
static long archive_write(void *ctx, const void *data, size_t length)
{
    (void)ctx;
    if (!durable_write(&s_message_file, MESSAGE_DIR, "msg", &s_message_segment, MESSAGE_SEGMENTS,
                       (const char *)data, length)) return -1;
    return (long)length;
}

/* Writes the buffered records and counts them only once they are on the card. */
static bool flush_archive(void)
{
    unsigned records = mesh_archive_records(&s_message_archive);
    if (!records || s_writes_disabled) return true;   /* nothing to do, or the card is gone */
    if (!mesh_archive_flush(&s_message_archive)) { mark_failure(); return false; }
    portENTER_CRITICAL(&s_status_mux); s_status.persisted_events += records; portEXIT_CRITICAL(&s_status_mux);
    return true;
}

static bool flush_history(void)
{
    if (!mesh_broadcast_ready()) return true;
    if (!mesh_broadcast_flush()) { mark_failure(); return false; }
    return true;
}

static bool flush_files(void)
{
    bool ok=s_card&&!s_writes_disabled;
    if(s_message_file&&(fflush(s_message_file)!=0||fsync(fileno(s_message_file))!=0))ok=false;
    if(s_diag_file&&(fflush(s_diag_file)!=0||fsync(fileno(s_diag_file))!=0))ok=false;
    if(!ok)mark_failure();
    return ok;
}

static void persist_gap_marker(void)
{
    portENTER_CRITICAL(&s_status_mux);bool gap=s_status.persistence_gap;portEXIT_CRITICAL(&s_status_mux);
    if(!gap||s_gap_marker_written||!s_card)return;
    FILE *file=fopen(GAP_MARKER,"wb");if(!file){s_gap_marker_written=true;mark_failure();return;}
    bool ok=fwrite("gap\n",1,4,file)==4&&fflush(file)==0&&fsync(fileno(file))==0;
    if(fclose(file)!=0)ok=false;
    s_gap_marker_written=true;if(!ok)mark_failure();
}

static bool clear_gap_marker(uint32_t drops,uint32_t errors)
{
    if(!s_card||s_writes_disabled)return false;
    struct stat marker;if(stat(GAP_MARKER,&marker)==0){if(remove(GAP_MARKER)!=0)return false;}else if(errno!=ENOENT)return false;
    portENTER_CRITICAL(&s_status_mux);if(s_status.dropped_message_events!=drops||s_status.write_errors!=errors){portEXIT_CRITICAL(&s_status_mux);return false;}s_status.persistence_gap=false;portEXIT_CRITICAL(&s_status_mux);
    s_gap_marker_written=false;return true;
}

static void persist_message(const mesh_storage_message_t *message, bool sd_ok)
{
    bool broadcast = message && strcmp(message->kind, "broadcast") == 0;
    uint32_t seq = ++s_sequence;
    uint64_t t_us = (uint64_t)esp_timer_get_time();
    bool stored = false;
    if (sd_ok && !s_writes_disabled) {
        char record[MESH_STORAGE_RECORD_MAX]; size_t length = 0;
        if (mesh_storage_serialize(message, s_boot_id, seq, t_us, record, sizeof(record), &length) &&
            mesh_archive_add(&s_message_archive, record, length)) stored = true;
    }
    if (broadcast && mesh_broadcast_ready() && mesh_broadcast_add(message, s_boot_id, seq, t_us))
        stored = true;
    if (!stored) mark_failure();
}

static void persist_diag(const mesh_storage_diag_t *diag)
{
    char json[MESH_STORAGE_RECORD_MAX], record[MESH_STORAGE_RECORD_MAX]; size_t used=0;
    if (!appendf(json,sizeof(json),&used,"{\"v\":1,\"boot_id\":%u,\"seq\":%u,\"t_us\":%llu,\"type\":\"diag\",\"code\":",
        (unsigned)s_boot_id,(unsigned)++s_sequence,(unsigned long long)esp_timer_get_time()) ||
        !append_json_string(json,sizeof(json),&used,diag->code) || !appendf(json,sizeof(json),&used,",\"detail\":") ||
        !append_json_string(json,sizeof(json),&used,diag->detail) || !appendf(json,sizeof(json),&used,"}")) { mark_failure(); return; }
    uint32_t crc=mesh_storage_crc32((const uint8_t *)json,used);
    int n=snprintf(record,sizeof(record),"%08X %s\n",(unsigned)crc,json);
    if(n<0||(size_t)n>=sizeof(record)||!durable_write(&s_diag_file,DIAG_DIR,"diag",&s_diag_segment,DIAG_SEGMENTS,record,(size_t)n)){mark_failure();return;}
    portENTER_CRITICAL(&s_status_mux);++s_status.persisted_events;portEXIT_CRITICAL(&s_status_mux);
}

enum { TEST_CONFIG, TEST_CARD_INIT, TEST_CARD_INFO, TEST_MOUNT, TEST_DIRS, TEST_SPACE,
       TEST_WRITE, TEST_READBACK, TEST_THROUGHPUT, TEST_FILEOPS, TEST_LIVE, TEST_CLEANUP };
enum { PHASE_DIRS, PHASE_STALE, PHASE_SPACE, PHASE_WRITE_OPEN, PHASE_WRITE_CHUNK, PHASE_WRITE_SYNC,
       PHASE_READ_OPEN, PHASE_READ_CHUNK, PHASE_READ_CLOSE, PHASE_THROUGHPUT,
       PHASE_FILEOPS, PHASE_LIVE, PHASE_CLEANUP, PHASE_UNMOUNT, PHASE_DONE };

static const char *const s_test_step_names[MESH_STORAGE_TEST_STEPS] = {
    "config", "card_init", "card_info", "mount", "dirs", "space", "write",
    "readback", "throughput", "fileops", "live_counters", "cleanup"
};
static void test_step(uint32_t index, const char *result, const char *detail, uint32_t duration_ms)
{
    if (index >= MESH_STORAGE_TEST_STEPS) return;
    portENTER_CRITICAL(&s_status_mux);
    snprintf(s_test_status.steps[index].result, sizeof(s_test_status.steps[index].result), "%s", result);
    snprintf(s_test_status.steps[index].detail, sizeof(s_test_status.steps[index].detail), "%s", detail ? detail : "");
    s_test_status.steps[index].duration_ms = duration_ms;
    if (index + 1 > s_test_status.progress) s_test_status.progress = index + 1;
    portEXIT_CRITICAL(&s_status_mux);
}

static uint32_t elapsed_ms(uint64_t start)
{
    uint64_t elapsed = (uint64_t)esp_timer_get_time() - start;
    return elapsed / 1000U > UINT32_MAX ? UINT32_MAX : (uint32_t)(elapsed / 1000U);
}

static const char *test_errno_name(int error)
{
    switch (error) {
    case ENOSPC: return "ENOSPC";
    case EROFS: return "EROFS";
    case EIO: return "EIO";
    case ENOENT: return "ENOENT";
    case EACCES: return "EACCES";
    default: return "errno";
    }
}

static void test_hint(mesh_sdtest_hint_t hint)
{
    const char *value = mesh_sdtest_hint(hint);
    portENTER_CRITICAL(&s_status_mux);
    snprintf(s_test_status.hint, sizeof(s_test_status.hint), "%s", value);
    portEXIT_CRITICAL(&s_status_mux);
}

static void test_finish(const char *terminal_state)
{
    bool failed = false, warned = false;
    portENTER_CRITICAL(&s_status_mux);
    for (size_t i = 0; i < s_test_status.step_count; ++i) {
        failed |= strcmp(s_test_status.steps[i].result, "fail") == 0;
        warned |= strcmp(s_test_status.steps[i].result, "warn") == 0;
    }
    if (terminal_state) snprintf(s_test_status.state, sizeof(s_test_status.state), "%s", terminal_state);
    else snprintf(s_test_status.state, sizeof(s_test_status.state), "done");
    snprintf(s_test_status.result, sizeof(s_test_status.result), "%s", terminal_state ? terminal_state : failed ? "fail" : warned ? "warn" : "pass");
    if (terminal_state && !strcmp(terminal_state, "timeout"))
        snprintf(s_test_status.summary, sizeof(s_test_status.summary), "Test exceeded its time limit; scratch cleanup was attempted.");
    else if (failed) snprintf(s_test_status.summary, sizeof(s_test_status.summary), "One or more required checks failed.");
    else if (warned) snprintf(s_test_status.summary, sizeof(s_test_status.summary), "Card is usable with warnings or checks skipped.");
    else snprintf(s_test_status.summary, sizeof(s_test_status.summary), "All requested checks passed.");
    if (s_test.probe && !failed && (!terminal_state || strcmp(terminal_state, "timeout")))
        snprintf(s_test_status.summary, sizeof(s_test_status.summary), warned ? "Card works now with warnings. Reboot the node to resume persistence." : "Card works now. Reboot the node to resume persistence.");
    portEXIT_CRITICAL(&s_status_mux);
    mesh_storage_diag_t diag = {.code="sd_selftest_result"};
    snprintf(diag.detail, sizeof(diag.detail), "test_id=%u state=%s", (unsigned)s_test.id,
             terminal_state ? terminal_state : (failed ? "fail" : warned ? "warn" : "pass"));
    (void)mesh_storage_submit_diag_event(&diag);
    portENTER_CRITICAL(&s_status_mux); s_test_last_finished_us = (uint64_t)esp_timer_get_time(); portEXIT_CRITICAL(&s_status_mux);
    s_test.active = false;
    s_test.phase = PHASE_DONE;
}

static bool test_make_dir(const char *path)
{
    if (mkdir(path, 0775) == 0 || errno == EEXIST) {
        struct stat st;
        return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
    }
    return false;
}

static void test_card_info(void)
{
    if (!s_card) return;
    uint64_t capacity = (uint64_t)s_card->csd.capacity * s_card->csd.sector_size;
    const char *type = capacity <= 2ULL*1024*1024*1024 ? "SDSC" : capacity <= 32ULL*1024*1024*1024 ? "SDHC" : "SDXC";
    char product[8] = {0}; size_t used = 0;
    for (size_t i = 0; i < sizeof(s_card->cid.name) && s_card->cid.name[i] && used + 1 < sizeof(product); ++i) {
        unsigned char c = (unsigned char)s_card->cid.name[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-') product[used++] = (char)c;
    }
    if (!product[0]) snprintf(product, sizeof(product), "unknown");
    portENTER_CRITICAL(&s_status_mux);
    snprintf(s_test_status.card_type, sizeof(s_test_status.card_type), "%s", type);
    snprintf(s_test_status.product_name, sizeof(s_test_status.product_name), "%s", product);
    s_test_status.card_bytes = capacity;
    s_test_status.negotiated_clock_khz = (uint32_t)s_card->real_freq_khz;
    portEXIT_CRITICAL(&s_status_mux);
}

static bool test_filesystem_info(void)
{
    DWORD free_clusters = 0; FATFS *fs = NULL;
    FRESULT result = f_getfree("0:", &free_clusters, &fs);
    if (result != FR_OK || !fs) return false;
    uint64_t cluster = (uint64_t)fs->csize * (s_card ? s_card->csd.sector_size : 512U);
    uint64_t total = fs->n_fatent > 2 ? (uint64_t)(fs->n_fatent - 2U) * cluster : 0;
    uint64_t free = (uint64_t)free_clusters * cluster;
    const char *type = fs->fs_type == FS_FAT12 ? "FAT12" : fs->fs_type == FS_FAT16 ? "FAT16" :
                       fs->fs_type == FS_FAT32 ? "FAT32" :
#if FF_FS_EXFAT
                       fs->fs_type == FS_EXFAT ? "exFAT" :
#endif
                       "unknown";
    portENTER_CRITICAL(&s_status_mux);
    snprintf(s_test_status.filesystem, sizeof(s_test_status.filesystem), "%s", type);
    s_test_status.cluster_bytes = (uint32_t)cluster;
    s_test_status.fs_total_bytes = total;
    s_test_status.fs_free_bytes = free;
    portEXIT_CRITICAL(&s_status_mux);
    return true;
}

static void test_begin(const storage_event_t *event, bool production_mounted)
{
    memset(&s_test, 0, sizeof(s_test));
    s_test.active = true;
    s_test.id = event->test_id;
    s_test.probe = !production_mounted;
    s_test.total_bytes = event->test_mode == MESH_STORAGE_TEST_QUICK ? SD_TEST_QUICK_BYTES : SD_TEST_FULL_BYTES;
    s_test.started_us = (uint64_t)esp_timer_get_time();
    s_test.phase = PHASE_DIRS;
    portENTER_CRITICAL(&s_status_mux);
    memset(&s_test_status, 0, sizeof(s_test_status));
    snprintf(s_test_status.state, sizeof(s_test_status.state), "running");
    snprintf(s_test_status.mode, sizeof(s_test_status.mode), "%s", event->test_mode == MESH_STORAGE_TEST_QUICK ? "quick" : "full");
    snprintf(s_test_status.summary, sizeof(s_test_status.summary), "SD test is running.");
    s_test_status.test_id = event->test_id;
    s_test_status.total_steps = MESH_STORAGE_TEST_STEPS;
    s_test_status.step_count = MESH_STORAGE_TEST_STEPS;
    for (size_t i = 0; i < MESH_STORAGE_TEST_STEPS; ++i) {
        snprintf(s_test_status.steps[i].name, sizeof(s_test_status.steps[i].name), "%s", s_test_step_names[i]);
        snprintf(s_test_status.steps[i].result, sizeof(s_test_status.steps[i].result), "skip");
    }
    portEXIT_CRITICAL(&s_status_mux);
    char detail[96];
    snprintf(detail, sizeof(detail), "SPI3 CS=%d SCK=%d MOSI=%d MISO=%d clock=%u kHz mount=%s",
             SD_CS_GPIO, SD_SCK_GPIO, SD_MOSI_GPIO, SD_MISO_GPIO, SD_SPI_CLOCK_KHZ, MOUNT_POINT);
    test_step(TEST_CONFIG, "pass", detail, 0);
    mesh_storage_diag_t diag = {.code="sd_selftest_start"};
    snprintf(diag.detail, sizeof(diag.detail), "test_id=%u mode=%s", (unsigned)event->test_id,
             event->test_mode == MESH_STORAGE_TEST_QUICK ? "quick" : "full");
    (void)mesh_storage_submit_diag_event(&diag);
    if (!production_mounted) {
        esp_err_t err = mount_card(false);
        if (err != ESP_OK) {
            char raw[64]; snprintf(raw, sizeof(raw), "SD probe/mount returned %s (0x%x)", esp_err_to_name(err), (unsigned)err);
            test_step(TEST_CARD_INIT, "fail", raw, elapsed_ms(s_test.started_us));
            if (err == ESP_FAIL) {
                test_step(TEST_MOUNT, "fail", "FAT mount failed; card init may have succeeded.", 0);
                test_hint(MESH_SDTEST_HINT_NO_FILESYSTEM);
            } else {
                test_step(TEST_MOUNT, "skip", raw, 0);
                test_hint(err == ESP_ERR_TIMEOUT || err == ESP_ERR_NOT_FOUND ? MESH_SDTEST_HINT_NO_CARD :
                          err == ESP_ERR_INVALID_RESPONSE ? MESH_SDTEST_HINT_BAD_RESPONSE : MESH_SDTEST_HINT_OTHER);
            }
            test_finish(NULL);
            return;
        }
    }
    test_step(TEST_CARD_INIT, "pass", production_mounted ? "Existing storage mount is active." : "SD SPI probe and FAT mount succeeded.", 0);
    test_card_info();
    test_step(TEST_CARD_INFO, "pass", "Sanitized product name; serial number omitted.", 0);
    test_step(TEST_MOUNT, "pass", "FAT filesystem is mounted.", 0);
    if (!test_filesystem_info()) {
        if (!s_test.probe) mark_failure();
        test_step(TEST_SPACE, "fail", "FatFs could not report volume geometry or free space.", 0);
        test_hint(MESH_SDTEST_HINT_NO_FILESYSTEM);
        s_test.phase = PHASE_LIVE;
        return;
    }
    s_test.buffer = heap_caps_malloc(MESH_SDTEST_CHUNK, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!s_test.buffer) {
        test_step(TEST_WRITE, "fail", "Could not allocate the 4 KiB internal test buffer.", 0);
        test_hint(MESH_SDTEST_HINT_OTHER);
        s_test.phase = PHASE_LIVE;
    }
}

static void test_io_failure(uint32_t step, const char *operation, int error, mesh_sdtest_hint_t hint)
{
    char detail[96];
    snprintf(detail, sizeof(detail), "%s: %s (%s)", operation, test_errno_name(error), strerror(error));
    if (s_test.file) { fclose(s_test.file); s_test.file = NULL; }
    s_test.write_failed = true;
    if (!s_test.probe) mark_failure();
    test_step(step, "fail", detail, step == TEST_WRITE ? elapsed_ms(s_test.write_started_us) : step == TEST_READBACK ? elapsed_ms(s_test.read_started_us) : elapsed_ms(s_test.fileops_started_us));
    test_hint(hint);
    s_test.phase = PHASE_LIVE;
}

static void storage_test_slice(void)
{
    if (!s_test.active) return;
#if MESH_DEBUG_DISPLAY
    SemaphoreHandle_t _spi_m = mesh_display_spi_mutex();
    if (_spi_m) xSemaphoreTake(_spi_m, portMAX_DELAY);
#endif
    uint64_t now = (uint64_t)esp_timer_get_time();
    uint32_t limit = s_test_status.mode[0] == 'q' ? SD_TEST_MAX_QUICK_MS : SD_TEST_MAX_FULL_MS;
    if (!s_test.timed_out && s_test.phase < PHASE_CLEANUP && now - s_test.started_us > (uint64_t)limit * 1000U) {
        s_test.timed_out = true;
        test_hint(MESH_SDTEST_HINT_OTHER);
        s_test.phase = PHASE_CLEANUP;
        s_test.cleanup_index = 0;
    }
    switch (s_test.phase) {
    case PHASE_DIRS: {
        if (!test_make_dir(MOUNT_POINT "/meshroom") || !test_make_dir(SD_TEST_DIR)) {
            test_step(TEST_DIRS, "fail", "Could not create the fixed self-test directory.", elapsed_ms(s_test.started_us));
            test_hint(MESH_SDTEST_HINT_WRITE); s_test.phase = PHASE_LIVE; break;
        }
        test_step(TEST_DIRS, "pass", "Self-test directory exists; production files were not opened.", elapsed_ms(s_test.started_us));
        s_test.phase = PHASE_STALE; s_test.cleanup_index = 0; break;
    }
    case PHASE_STALE: {
        if (s_test.cleanup_index < sizeof(s_test_files)/sizeof(s_test_files[0])) {
            const char *path = s_test_files[s_test.cleanup_index++];
            if (remove(path) != 0 && errno != ENOENT) {
                test_step(TEST_DIRS, "fail", "Could not remove a stale fixed self-test file.", elapsed_ms(s_test.started_us));
                test_hint(MESH_SDTEST_HINT_WRITE); s_test.phase = PHASE_LIVE;
            }
        } else {
            test_step(TEST_DIRS, "pass", "Directory ready; stale fixed self-test files removed.", elapsed_ms(s_test.started_us));
            s_test.phase = PHASE_SPACE;
        }
        break;
    }
    case PHASE_SPACE: {
        portENTER_CRITICAL(&s_status_mux);
        uint64_t free_bytes = s_test_status.fs_free_bytes;
        portEXIT_CRITICAL(&s_status_mux);
        uint64_t required = (uint64_t)s_test.total_bytes + SD_TEST_SPACE_MARGIN;
        if (!free_bytes || free_bytes < required) {
            char detail[96]; snprintf(detail, sizeof(detail), "Free space %llu bytes; requires %llu including safety margin.", (unsigned long long)free_bytes, (unsigned long long)required);
            test_step(TEST_SPACE, "warn", detail, 0);
            test_step(TEST_WRITE, "skip", "Skipped because free space is below the safety threshold.", 0);
            test_step(TEST_READBACK, "skip", "Write checks were skipped.", 0);
            test_step(TEST_THROUGHPUT, "skip", "No write/read sample available.", 0);
            if (!strcmp(s_test_status.mode, "full")) test_step(TEST_FILEOPS, "skip", "File operations skipped because of low free space.", 0);
            s_test.skip_writes = true; s_test.phase = PHASE_LIVE;
        } else {
            test_step(TEST_SPACE, "pass", "Free space includes the required safety margin.", 0);
            s_test.phase = PHASE_WRITE_OPEN;
        }
        break;
    }
    case PHASE_WRITE_OPEN:
        s_test.write_started_us = (uint64_t)esp_timer_get_time();
        s_test.file = fopen(SD_TEST_FILE, "wb");
        if (!s_test.file) { int e = errno; test_io_failure(TEST_WRITE, "open", e, MESH_SDTEST_HINT_WRITE); break; }
        s_test.offset = 0; s_test.phase = PHASE_WRITE_CHUNK; break;
    case PHASE_WRITE_CHUNK:
        if (s_test.offset >= s_test.total_bytes) { s_test.phase = PHASE_WRITE_SYNC; break; }
        {
            size_t length = s_test.total_bytes - s_test.offset;
            if (length > MESH_SDTEST_CHUNK) length = MESH_SDTEST_CHUNK;
            mesh_sdtest_pattern(s_test.buffer, length, s_test.offset, SD_TEST_SEED);
            if (fwrite(s_test.buffer, 1, length, s_test.file) != length) {
                int e = errno ? errno : EIO; test_io_failure(TEST_WRITE, "write", e, MESH_SDTEST_HINT_WRITE); break;
            }
            s_test.offset += (uint32_t)length;
        }
        break;
    case PHASE_WRITE_SYNC: {
        bool ok = fflush(s_test.file) == 0 && fsync(fileno(s_test.file)) == 0;
        int e = errno;
        if (fclose(s_test.file) != 0) { ok = false; e = errno; }
        s_test.file = NULL;
        if (!ok) { test_io_failure(TEST_WRITE, "flush/fsync/close", e ? e : EIO, MESH_SDTEST_HINT_WRITE); break; }
        uint32_t ms = elapsed_ms(s_test.write_started_us); if (!ms) ms = 1;
        test_step(TEST_WRITE, "pass", "Temporary pattern written, fflush and fsync succeeded.", ms);
        s_test.offset = 0; s_test.mismatches = 0; s_test.first_mismatch = 0;
        s_test.phase = PHASE_READ_OPEN; break;
    }
    case PHASE_READ_OPEN:
        s_test.read_started_us = (uint64_t)esp_timer_get_time();
        s_test.file = fopen(SD_TEST_FILE, "rb");
        if (!s_test.file) { int e = errno; test_io_failure(TEST_READBACK, "reopen", e, MESH_SDTEST_HINT_BAD_RESPONSE); break; }
        s_test.offset = 0; s_test.phase = PHASE_READ_CHUNK; break;
    case PHASE_READ_CHUNK:
        if (s_test.offset >= s_test.total_bytes) { s_test.phase = PHASE_READ_CLOSE; break; }
        {
            size_t length = s_test.total_bytes - s_test.offset;
            if (length > MESH_SDTEST_CHUNK) length = MESH_SDTEST_CHUNK;
            size_t got = fread(s_test.buffer, 1, length, s_test.file);
            if (got != length) { int e = errno ? errno : EIO; test_io_failure(TEST_READBACK, "read", e, MESH_SDTEST_HINT_BAD_RESPONSE); break; }
            size_t first = 0; uint32_t mismatches = 0;
            bool match = mesh_sdtest_compare(s_test.buffer, length, s_test.offset, SD_TEST_SEED, &first, &mismatches);
            if (mismatches && !s_test.mismatches) s_test.first_mismatch = (size_t)s_test.offset + first;
            s_test.mismatches += mismatches;
            s_test.offset += (uint32_t)length;
            if (!match && !s_test_status.hint[0]) test_hint(MESH_SDTEST_HINT_MISMATCH);
        }
        break;
    case PHASE_READ_CLOSE: {
        if (fclose(s_test.file) != 0) { s_test.file = NULL; test_io_failure(TEST_READBACK, "close", errno ? errno : EIO, MESH_SDTEST_HINT_BAD_RESPONSE); break; }
        s_test.file = NULL;
        char detail[96];
        if (s_test.mismatches) {
            snprintf(detail, sizeof(detail), "%u mismatches; first at byte offset %u.", (unsigned)s_test.mismatches, (unsigned)s_test.first_mismatch);
            test_step(TEST_READBACK, "fail", detail, elapsed_ms(s_test.read_started_us)); test_hint(MESH_SDTEST_HINT_MISMATCH);
        } else test_step(TEST_READBACK, "pass", "All bytes matched the deterministic pattern.", elapsed_ms(s_test.read_started_us));
        s_test.phase = PHASE_THROUGHPUT; break;
    }
    case PHASE_THROUGHPUT: {
        uint32_t write_ms = elapsed_ms(s_test.write_started_us), read_ms = elapsed_ms(s_test.read_started_us);
        if (!write_ms) write_ms = 1;
        if (!read_ms) read_ms = 1;
        uint32_t write_rate = mesh_sdtest_kbps(s_test.total_bytes, write_ms);
        uint32_t read_rate = mesh_sdtest_kbps(s_test.total_bytes, read_ms);
        portENTER_CRITICAL(&s_status_mux); s_test_status.write_kbps = write_rate; s_test_status.read_kbps = read_rate; portEXIT_CRITICAL(&s_status_mux);
        char detail[96]; snprintf(detail, sizeof(detail), "Write %u KB/s; read %u KB/s; below %u KB/s is labeled slow.", (unsigned)write_rate, (unsigned)read_rate, SD_TEST_SLOW_KBPS);
        test_step(TEST_THROUGHPUT, write_rate < SD_TEST_SLOW_KBPS || read_rate < SD_TEST_SLOW_KBPS ? "warn" : "pass", detail, 0);
        if (write_rate < SD_TEST_SLOW_KBPS || read_rate < SD_TEST_SLOW_KBPS) test_hint(MESH_SDTEST_HINT_NONE);
        s_test.phase = PHASE_FILEOPS; s_test.fileops_index = 0; s_test.fileops_started_us = (uint64_t)esp_timer_get_time(); break;
    }
    case PHASE_FILEOPS:
        if (!strcmp(s_test_status.mode, "quick")) {
            test_step(TEST_FILEOPS, "skip", "Full test only.", 0); s_test.phase = PHASE_LIVE; break;
        }
        if (s_test.fileops_index == 0) {
            FILE *f = fopen(SD_TEST_OP_CREATE, "wb"); if (!f) { test_io_failure(TEST_FILEOPS,"create",errno,MESH_SDTEST_HINT_WRITE); break; }
            bool ok = fwrite("meshroom",1,8,f)==8; int e=errno; if(fclose(f)!=0){ok=false;e=errno;} if(!ok){test_io_failure(TEST_FILEOPS,"create",e?e:EIO,MESH_SDTEST_HINT_WRITE);break;}
        } else if (s_test.fileops_index == 1) {
            FILE *f=fopen(SD_TEST_OP_CREATE,"ab");if(!f){test_io_failure(TEST_FILEOPS,"append open",errno,MESH_SDTEST_HINT_WRITE);break;}
            bool ok=fwrite("-sd-test",1,8,f)==8;int e=errno;if(fclose(f)!=0){ok=false;e=errno;}if(!ok){test_io_failure(TEST_FILEOPS,"append",e?e:EIO,MESH_SDTEST_HINT_WRITE);break;}
        } else if (s_test.fileops_index == 2) {
            if(rename(SD_TEST_OP_CREATE,SD_TEST_OP_RENAMED)!=0){test_io_failure(TEST_FILEOPS,"rename",errno,MESH_SDTEST_HINT_WRITE);break;}
        } else if (s_test.fileops_index == 3) {
            struct stat st;int result=stat(SD_TEST_OP_RENAMED,&st);if(result!=0||st.st_size!=16){test_io_failure(TEST_FILEOPS,"stat",result!=0?(errno?errno:EIO):EIO,MESH_SDTEST_HINT_WRITE);break;}
        } else if (s_test.fileops_index == 4) {
            DIR *dir=opendir(SD_TEST_DIR);if(!dir){test_io_failure(TEST_FILEOPS,"list open",errno,MESH_SDTEST_HINT_WRITE);break;}
            bool found=false;struct dirent *entry;unsigned scanned=0;errno=0;while(scanned++<64&&(entry=readdir(dir))!=NULL)if(!strcmp(entry->d_name,"renamed.tmp"))found=true;
            int e=errno;closedir(dir);if(!found){test_io_failure(TEST_FILEOPS,"list",e?e:ENOENT,MESH_SDTEST_HINT_WRITE);break;}
        } else if (s_test.fileops_index == 5) {
            if(remove(SD_TEST_OP_APPEND)!=0&&errno!=ENOENT){test_io_failure(TEST_FILEOPS,"delete append file",errno,MESH_SDTEST_HINT_WRITE);break;}
            if(remove(SD_TEST_OP_RENAMED)!=0&&errno!=ENOENT){test_io_failure(TEST_FILEOPS,"delete renamed file",errno,MESH_SDTEST_HINT_WRITE);break;}
        } else {
            test_step(TEST_FILEOPS,"pass","Create, append, rename, stat, list, and delete succeeded.",elapsed_ms(s_test.fileops_started_us));
            s_test.phase=PHASE_LIVE;break;
        }
        ++s_test.fileops_index; break;
    case PHASE_LIVE: {
        mesh_storage_status_t status; mesh_storage_status(&status);
        char detail[96];snprintf(detail,sizeof(detail),"state=%s dropped=%u write_errors=%u persistence_gap=%s",status.state,(unsigned)status.dropped_message_events,(unsigned)status.write_errors,status.persistence_gap?"true":"false");
        test_step(TEST_LIVE,"pass",detail,0);s_test.phase=PHASE_CLEANUP;s_test.cleanup_index=0;break;
    }
    case PHASE_CLEANUP:
        if (s_test.file) { if (fclose(s_test.file)!=0) s_test.cleanup_failed=true; s_test.file=NULL; }
        if (s_test.cleanup_index < sizeof(s_test_files)/sizeof(s_test_files[0])) {
            const char *path=s_test_files[s_test.cleanup_index++];
            if(remove(path)!=0&&errno!=ENOENT)s_test.cleanup_failed=true;
            struct stat st;if(stat(path,&st)==0||errno!=ENOENT)s_test.cleanup_failed=true;
            break;
        }
        if(s_test.buffer){heap_caps_free(s_test.buffer);s_test.buffer=NULL;}
        s_test.phase=s_test.probe?PHASE_UNMOUNT:PHASE_DONE;break;
    case PHASE_UNMOUNT: {
        esp_err_t err=ESP_OK;
        if(s_card){err=esp_vfs_fat_sdcard_unmount(MOUNT_POINT,s_card);s_card=NULL;}
#if MESH_DEBUG_DISPLAY
        SemaphoreHandle_t _um = mesh_display_spi_mutex();
        if (_um) xSemaphoreTake(_um, portMAX_DELAY);
#endif
        esp_err_t free_err=release_sd_bus();if(err==ESP_OK)err=free_err;
#if MESH_DEBUG_DISPLAY
        if (_um) xSemaphoreGive(_um);
#endif
        if(err!=ESP_OK)s_test.cleanup_failed=true;
        s_test.phase=PHASE_DONE;break;
    }
    case PHASE_DONE: {
        if(s_test.cleanup_failed){if(!s_test.probe)mark_failure();test_step(TEST_CLEANUP,"fail","A fixed self-test scratch file could not be removed or verified absent.",0);test_hint(MESH_SDTEST_HINT_WRITE);}
        else test_step(TEST_CLEANUP,"pass",s_test.probe?"Scratch files absent; probe card unmounted and SPI bus freed.":"Scratch files removed and verified absent.",0);
        test_finish(s_test.timed_out?"timeout":NULL);break;
    }
    default: s_test.phase=PHASE_CLEANUP; break;
    }
#if MESH_DEBUG_DISPLAY
    if (_spi_m) xSemaphoreGive(_spi_m);
#endif
    if (s_test.active) vTaskDelay(1);
}

static void abort_test_for_reset(void)
{
    if (!s_test.active) return;
    if (s_test.file) { fclose(s_test.file); s_test.file = NULL; }
    if (s_test.buffer) { heap_caps_free(s_test.buffer); s_test.buffer = NULL; }
    s_test.active = false;
    portENTER_CRITICAL(&s_status_mux);
    snprintf(s_test_status.state, sizeof(s_test_status.state), "aborted");
    snprintf(s_test_status.result, sizeof(s_test_status.result), "aborted");
    snprintf(s_test_status.summary, sizeof(s_test_status.summary), "Interrupted by factory reset.");
    portEXIT_CRITICAL(&s_status_mux);
}

typedef enum { EV_CONTINUE, EV_STOP, EV_BREAK } ev_action_t;

/* Processes one queued event. Returns EV_STOP/EV_BREAK to exit the task loop;
 * on a successful factory reset EV_BREAK also disables writes and clears the
 * persistence gap; the caller stores event.waiter before goto done. */
static ev_action_t storage_handle_event(storage_event_t *event, bool mounted)
{
    if (event->type == EVENT_STOP) return EV_STOP;
    if (event->type == EVENT_MESSAGE) { process_message_event(&event->message, mounted); return EV_CONTINUE; }
    if (event->type == EVENT_TEST && !s_test.active) { test_begin(event, mounted); return EV_CONTINUE; }
    if (event->type == EVENT_FACTORY_RESET && event->waiter) {
        abort_test_for_reset();
        esp_err_t clear_err = factory_clear_files();
        portENTER_CRITICAL(&s_status_mux); s_factory_clear_result = clear_err; portEXIT_CRITICAL(&s_status_mux);
        if (clear_err == ESP_OK) {
            s_writes_disabled = true;
            portENTER_CRITICAL(&s_status_mux); s_status.persistence_gap = false; portEXIT_CRITICAL(&s_status_mux);
            return EV_BREAK;
        }
        if (clear_err != ESP_ERR_NOT_SUPPORTED) mark_failure();
        xTaskNotifyGive(event->waiter);
        return EV_CONTINUE;
    }
    if (event->type == EVENT_FLUSH && event->waiter) {
        TaskHandle_t waiter = event->waiter;
        while (xQueueReceive(s_diagnostics, event, 0) == pdTRUE) persist_diag(&event->diag);
        s_last_flush_ok = flush_archive() && flush_history() && flush_files();
        xTaskNotifyGive(waiter);
        return EV_CONTINUE;
    }
    if (event->type == EVENT_CLEAR_GAP && event->waiter) {
        TaskHandle_t waiter = event->waiter;
        uint32_t drops = event->gap_drop_snapshot, errors = event->error_snapshot;
        while (xQueueReceive(s_diagnostics, event, 0) == pdTRUE) persist_diag(&event->diag);
        s_last_flush_ok = flush_archive() && flush_history() && flush_files();
        if (s_last_flush_ok) s_last_flush_ok = clear_gap_marker(drops, errors);
        xTaskNotifyGive(waiter);
        return EV_CONTINUE;
    }
    return EV_CONTINUE;
}

static void storage_task(void *arg)
{
    (void)arg;
    bool mounted = false;
    TaskHandle_t reset_waiter = NULL;
    s_history = mesh_history_littlefs();
    if (s_history && s_history->mount(true) == ESP_OK && mesh_broadcast_open() >= 0) {
        s_history_mounted = true;
        ESP_LOGI(TAG, "LittleFS broadcast history ready");
    } else {
        s_history_mounted = false;
        ESP_LOGW(TAG, "LittleFS broadcast history unavailable");
    }
    for (unsigned attempt=0; attempt<SD_RETRIES; ++attempt) {
        esp_err_t err = mount_card(true);
        if (err == ESP_OK) { mounted=true; break; }
        ESP_LOGW(TAG, "SD mount attempt %u failed: %s (0x%x)", (unsigned)(attempt + 1), esp_err_to_name(err), (unsigned)err);
        if (attempt + 1 < SD_RETRIES) vTaskDelay(pdMS_TO_TICKS(250U << attempt));
    }
    if (!mounted) {
        if (s_history_mounted) { set_state("mounted", true, true); ESP_LOGW(TAG, "SD unavailable after %u attempts; flash broadcast history active", SD_RETRIES); }
        else { set_state("unavailable", false, false); ESP_LOGW(TAG,"SD unavailable after %u bounded attempts",SD_RETRIES); }
    }
    portENTER_CRITICAL(&s_status_mux); s_recovery_in_progress=true; portEXIT_CRITICAL(&s_status_mux);
    recover_flash_broadcasts();
    portENTER_CRITICAL(&s_status_mux); s_recovery_in_progress=false; portEXIT_CRITICAL(&s_status_mux);
    ESP_LOGI(TAG, "history recovery: %u rows", (unsigned)s_recovery_count);
    mesh_storage_diag_t boot = { .code="boot", .detail="storage task started" };
    if (mounted&&!s_writes_disabled) persist_diag(&boot);
    for (;;) {
        storage_event_t event;
        if (xQueueReceive(s_messages, &event, pdMS_TO_TICKS(100)) == pdTRUE) {
            ev_action_t action = storage_handle_event(&event, mounted);
            if (action == EV_STOP) goto done;
            if (action == EV_BREAK) { reset_waiter = event.waiter; goto done; }
        }
        while (xQueueReceive(s_messages, &event, 0) == pdTRUE) {
            ev_action_t action = storage_handle_event(&event, mounted);
            if (action == EV_STOP) goto done;
            if (action == EV_BREAK) { reset_waiter = event.waiter; goto done; }
        }
        if (mounted && xQueueReceive(s_diagnostics, &event, 0) == pdTRUE) persist_diag(&event.diag);
        /* The queue just drained, so the burst is over: write what it left
         * buffered instead of waiting for a fourth record that may never come. */
        if (mounted) flush_archive();
        if (s_history_mounted) flush_history();
        if(mounted)persist_gap_marker();
        storage_test_slice();
    }
done:
    if (!s_writes_disabled) flush_archive();   /* do not re-degrade a card a reset cleaned */
    if (s_history_mounted) { (void)mesh_broadcast_flush(); mesh_broadcast_close(); }
    if (s_message_file) { fflush(s_message_file); fsync(fileno(s_message_file)); fclose(s_message_file); s_message_file=NULL; }
    if (s_diag_file) { fflush(s_diag_file); fsync(fileno(s_diag_file)); fclose(s_diag_file); s_diag_file=NULL; }
    esp_err_t stop_err=ESP_OK;
    if (s_card) {
#if MESH_DEBUG_DISPLAY
        SemaphoreHandle_t _um = mesh_display_spi_mutex();
        if (_um) xSemaphoreTake(_um, portMAX_DELAY);
#endif
        stop_err=esp_vfs_fat_sdcard_unmount(MOUNT_POINT,s_card); s_card=NULL; esp_err_t bus_err=release_sd_bus();if(stop_err==ESP_OK)stop_err=bus_err;
#if MESH_DEBUG_DISPLAY
        if (_um) xSemaphoreGive(_um);
#endif
    }
    if(reset_waiter&&stop_err!=ESP_OK){portENTER_CRITICAL(&s_status_mux);s_factory_clear_result=stop_err;portEXIT_CRITICAL(&s_status_mux);}
    if (s_history_mounted && s_history && s_history->unmount) (void)s_history->unmount();
    s_history_mounted = false;
    set_state("stopped",false,false); s_task=NULL;
    if(reset_waiter)xTaskNotifyGive(reset_waiter);
    vTaskDelete(NULL);
}

esp_err_t mesh_storage_init(uint32_t boot_id)
{
    if (s_initialized) return ESP_ERR_INVALID_STATE;
    s_boot_id=boot_id; memset(&s_status,0,sizeof(s_status)); snprintf(s_status.state,sizeof(s_status.state),"starting");
    static const mesh_archive_io_t archive_io = {.write = archive_write, .ctx = NULL};
    mesh_archive_init(&s_message_archive, &archive_io);
    s_messages=xQueueCreate(MESSAGE_QUEUE_DEPTH,sizeof(storage_event_t));
    s_diagnostics=xQueueCreate(DIAG_QUEUE_DEPTH,sizeof(storage_event_t));
    s_recovered=xQueueCreate(RECOVERY_QUEUE_DEPTH,sizeof(mesh_storage_message_t));
    if(!s_messages||!s_diagnostics||!s_recovered){if(s_messages)vQueueDelete(s_messages);if(s_diagnostics)vQueueDelete(s_diagnostics);if(s_recovered)vQueueDelete(s_recovered);s_messages=s_diagnostics=s_recovered=NULL;snprintf(s_status.state,sizeof(s_status.state),"unavailable");return ESP_ERR_NO_MEM;}
    s_initialized=true;
    if(xTaskCreate(storage_task,"mesh_sd",STORAGE_STACK_BYTES,NULL,3,&s_task)!=pdPASS){s_initialized=false;vQueueDelete(s_messages);vQueueDelete(s_diagnostics);vQueueDelete(s_recovered);s_messages=s_diagnostics=s_recovered=NULL;snprintf(s_status.state,sizeof(s_status.state),"unavailable");return ESP_ERR_NO_MEM;}
    return ESP_OK;
}

bool mesh_storage_submit_message_event(const mesh_storage_message_t *message)
{
    if(!message)return false;
    if(!s_initialized){portENTER_CRITICAL(&s_status_mux);++s_status.dropped_message_events;++s_status.failed_events;s_status.persistence_gap=true;portEXIT_CRITICAL(&s_status_mux);return false;}
    storage_event_t event={.type=EVENT_MESSAGE,.message=*message};
    if(xQueueSend(s_messages,&event,0)!=pdTRUE){portENTER_CRITICAL(&s_status_mux);++s_status.dropped_message_events;++s_status.failed_events;s_status.persistence_gap=true;portEXIT_CRITICAL(&s_status_mux);mesh_storage_diag_t diag={.code="message_queue_drop",.detail="message event queue full"};(void)mesh_storage_submit_diag_event(&diag);return false;}
    return true;
}

bool mesh_storage_submit_diag_event(const mesh_storage_diag_t *diag)
{
    if(!diag)return false;
    if(!s_initialized||!strnlen(diag->code,sizeof(diag->code))||strnlen(diag->code,sizeof(diag->code))==sizeof(diag->code)||strnlen(diag->detail,sizeof(diag->detail))==sizeof(diag->detail)){portENTER_CRITICAL(&s_status_mux);++s_status.dropped_diag_events;portEXIT_CRITICAL(&s_status_mux);return false;}
    portENTER_CRITICAL(&s_status_mux);s_recent_diags[s_recent_diag_next]=*diag;s_recent_diag_next=(s_recent_diag_next+1U)%24U;if(s_recent_diag_count<24U)++s_recent_diag_count;portEXIT_CRITICAL(&s_status_mux);
    storage_event_t event={.type=EVENT_DIAG,.diag=*diag};
    if(xQueueSend(s_diagnostics,&event,0)!=pdTRUE){portENTER_CRITICAL(&s_status_mux);++s_status.dropped_diag_events;portEXIT_CRITICAL(&s_status_mux);return false;}
    return true;
}

size_t mesh_storage_recent_diagnostics(mesh_storage_diag_t *out,size_t capacity)
{
    if(!out||!capacity)return 0;
    portENTER_CRITICAL(&s_status_mux);
    size_t count=s_recent_diag_count<capacity?s_recent_diag_count:capacity;
    size_t first=(s_recent_diag_next+24U-s_recent_diag_count)%24U;
    if(s_recent_diag_count>count)first=(first+s_recent_diag_count-count)%24U;
    for(size_t i=0;i<count;++i)out[i]=s_recent_diags[(first+i)%24U];
    portEXIT_CRITICAL(&s_status_mux);
    return count;
}

void mesh_storage_status(mesh_storage_status_t *out)
{
    if(!out)return;
    portENTER_CRITICAL(&s_status_mux);*out=s_status;portEXIT_CRITICAL(&s_status_mux);
    if(s_messages)out->queued_events=uxQueueMessagesWaiting(s_messages);
    if(!s_initialized&&!out->state[0])snprintf(out->state,sizeof(out->state),"disabled");
}

esp_err_t mesh_storage_test_start(mesh_storage_test_mode_t mode, uint32_t *test_id, uint32_t *retry_after_s)
{
    if (mode != MESH_STORAGE_TEST_QUICK && mode != MESH_STORAGE_TEST_FULL) return ESP_ERR_INVALID_ARG;
    if (retry_after_s) *retry_after_s = 0;
    if (!s_initialized || !s_task || !s_messages) return ESP_ERR_NOT_SUPPORTED;
    portENTER_CRITICAL(&s_status_mux);
    if (s_recovery_in_progress) { portEXIT_CRITICAL(&s_status_mux); return ESP_ERR_INVALID_STATE; }
    if (!strcmp(s_test_status.state, "running")) { portEXIT_CRITICAL(&s_status_mux); return ESP_ERR_INVALID_STATE; }
    uint64_t now = (uint64_t)esp_timer_get_time();
    if (s_test_last_finished_us && now - s_test_last_finished_us < SD_TEST_COOLDOWN_US) {
        uint32_t remaining = (uint32_t)((SD_TEST_COOLDOWN_US - (now - s_test_last_finished_us) + 999999U) / 1000000U);
        if (retry_after_s) *retry_after_s = remaining;
        portEXIT_CRITICAL(&s_status_mux);
        return ESP_ERR_TIMEOUT;
    }
    uint32_t id = s_test_status.test_id + 1U;
    if (!id) id = 1;
    memset(&s_test_status, 0, sizeof(s_test_status));
    s_test_status.test_id = id;
    snprintf(s_test_status.state, sizeof(s_test_status.state), "running");
    snprintf(s_test_status.mode, sizeof(s_test_status.mode), "%s", mode == MESH_STORAGE_TEST_QUICK ? "quick" : "full");
    snprintf(s_test_status.summary, sizeof(s_test_status.summary), "Queued; storage test will start shortly.");
    s_test_status.total_steps = MESH_STORAGE_TEST_STEPS;
    s_test_status.step_count = MESH_STORAGE_TEST_STEPS;
    for (size_t i = 0; i < MESH_STORAGE_TEST_STEPS; ++i) {
        snprintf(s_test_status.steps[i].name, sizeof(s_test_status.steps[i].name), "%s", s_test_step_names[i]);
        snprintf(s_test_status.steps[i].result, sizeof(s_test_status.steps[i].result), "skip");
    }
    snprintf(s_test_status.steps[TEST_CONFIG].result, sizeof(s_test_status.steps[TEST_CONFIG].result), "pass");
    snprintf(s_test_status.steps[TEST_CONFIG].detail, sizeof(s_test_status.steps[TEST_CONFIG].detail),
             "SPI3 CS=%d SCK=%d MOSI=%d MISO=%d clock=%u kHz mount=%s", SD_CS_GPIO, SD_SCK_GPIO, SD_MOSI_GPIO, SD_MISO_GPIO, SD_SPI_CLOCK_KHZ, MOUNT_POINT);
    portEXIT_CRITICAL(&s_status_mux);
    storage_event_t event = {.type=EVENT_TEST, .test_id=id, .test_mode=mode};
    if (xQueueSend(s_messages, &event, 0) != pdTRUE) {
        portENTER_CRITICAL(&s_status_mux);
        snprintf(s_test_status.state, sizeof(s_test_status.state), "idle");
        snprintf(s_test_status.summary, sizeof(s_test_status.summary), "Storage queue is busy; try again.");
        portEXIT_CRITICAL(&s_status_mux);
        return ESP_ERR_INVALID_STATE;
    }
    if (test_id) *test_id = id;
    return ESP_OK;
}

void mesh_storage_test_status(mesh_storage_test_status_t *out)
{
    if (!out) return;
    portENTER_CRITICAL(&s_status_mux);
    *out = s_test_status;
    if (!out->state[0] && s_initialized) {
        snprintf(out->state, sizeof(out->state), "idle");
        snprintf(out->summary, sizeof(out->summary), "Ready to test the microSD card.");
        out->total_steps = out->step_count = MESH_STORAGE_TEST_STEPS;
        for (size_t i = 0; i < MESH_STORAGE_TEST_STEPS; ++i) {
            snprintf(out->steps[i].name, sizeof(out->steps[i].name), "%s", s_test_step_names[i]);
            snprintf(out->steps[i].result, sizeof(out->steps[i].result), "skip");
        }
        snprintf(out->steps[TEST_CONFIG].result, sizeof(out->steps[TEST_CONFIG].result), "pass");
        snprintf(out->steps[TEST_CONFIG].detail, sizeof(out->steps[TEST_CONFIG].detail),
                 "SPI3 CS=%d SCK=%d MOSI=%d MISO=%d clock=%u kHz mount=%s", SD_CS_GPIO, SD_SCK_GPIO, SD_MOSI_GPIO, SD_MISO_GPIO, SD_SPI_CLOCK_KHZ, MOUNT_POINT);
    }
    if (!s_initialized && strcmp(out->state, "running") != 0) {
        snprintf(out->state, sizeof(out->state), "unavailable");
        snprintf(out->result, sizeof(out->result), "unavailable");
        snprintf(out->summary, sizeof(out->summary), "Storage task has not started; configure node identity first.");
    }
    portEXIT_CRITICAL(&s_status_mux);
}

esp_err_t mesh_storage_factory_clear(uint32_t timeout_ms)
{
    if (!s_initialized || !s_task || !s_messages) return ESP_ERR_NOT_SUPPORTED;
    storage_event_t event = {.type=EVENT_FACTORY_RESET, .waiter=xTaskGetCurrentTaskHandle()};
    if (xQueueSend(s_messages, &event, 0) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (!ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(timeout_ms))) return ESP_ERR_TIMEOUT;
    portENTER_CRITICAL(&s_status_mux);
    esp_err_t result = s_factory_clear_result;
    portEXIT_CRITICAL(&s_status_mux);
    return result;
}

bool mesh_storage_load_recent(mesh_storage_message_t *out,uint32_t timeout_ms)
{
    return out&&s_recovered&&xQueueReceive(s_recovered,out,pdMS_TO_TICKS(timeout_ms))==pdTRUE;
}

void mesh_storage_ack_recovery(const mesh_storage_message_t *record)
{
    if(!record)return;
    for(size_t i=0;i<s_recovery_count;++i)if(!s_recovery_acked[i]&&same_stored_message(&s_recovery[i],record)){
        portENTER_CRITICAL(&s_status_mux);s_recovery_acked[i]=true;if(s_recovery_pending)--s_recovery_pending;portEXIT_CRITICAL(&s_status_mux);return;
    }
}

void mesh_storage_defer_recovery(const mesh_storage_message_t *record)
{
    if(record&&s_recovered)(void)xQueueSend(s_recovered,record,0);
}

esp_err_t mesh_storage_flush(uint32_t timeout_ms)
{
    if(!s_initialized||!s_task)return ESP_ERR_INVALID_STATE;
    storage_event_t event={.type=EVENT_FLUSH,.waiter=xTaskGetCurrentTaskHandle()};
    if(xQueueSend(s_messages,&event,0)!=pdTRUE)return ESP_ERR_TIMEOUT;
    if(!ulTaskNotifyTake(pdTRUE,pdMS_TO_TICKS(timeout_ms)))return ESP_ERR_TIMEOUT;
    return s_last_flush_ok?ESP_OK:ESP_FAIL;
}

esp_err_t mesh_storage_clear_gap(uint32_t timeout_ms)
{
    if(!s_initialized||!s_task)return ESP_ERR_INVALID_STATE;
    storage_event_t event={.type=EVENT_CLEAR_GAP,.waiter=xTaskGetCurrentTaskHandle()};
    portENTER_CRITICAL(&s_status_mux);event.gap_drop_snapshot=s_status.dropped_message_events;event.error_snapshot=s_status.write_errors;portEXIT_CRITICAL(&s_status_mux);
    if(xQueueSend(s_messages,&event,0)!=pdTRUE)return ESP_ERR_TIMEOUT;
    if(!ulTaskNotifyTake(pdTRUE,pdMS_TO_TICKS(timeout_ms)))return ESP_ERR_TIMEOUT;
    portENTER_CRITICAL(&s_status_mux);bool gap=s_status.persistence_gap;portEXIT_CRITICAL(&s_status_mux);
    return s_last_flush_ok&&!gap?ESP_OK:ESP_FAIL;
}

void mesh_storage_deinit(void)
{
    if(!s_initialized||!s_messages)return;
    storage_event_t event={.type=EVENT_STOP};
    (void)xQueueSend(s_messages,&event,0);
    s_initialized=false;
}

esp_err_t mesh_storage_backup(uint32_t *records, uint32_t timeout_ms)
{
    (void)records;
    (void)timeout_ms;
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t mesh_storage_restore(uint32_t *records, uint32_t timeout_ms)
{
    (void)records;
    (void)timeout_ms;
    return ESP_ERR_NOT_SUPPORTED;
}
