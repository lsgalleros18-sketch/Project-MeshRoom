#ifndef MESH_STORAGE_H
#define MESH_STORAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define MESH_STORAGE_NAME_MAX 25
#define MESH_STORAGE_TEXT_MAX 217
#define MESH_STORAGE_STATUS_MAX 24
#define MESH_STORAGE_RECORD_MAX 1536
#define MESH_STORAGE_TEST_STEPS 12
#define MESH_STORAGE_TEST_DETAIL 96
#define MESH_STORAGE_TEST_SUMMARY 128
#define MESH_STORAGE_TEST_HINT 192

typedef struct {
    uint32_t msg_id;
    uint32_t record_boot_id;
    char source[16];
    char destination[16];
    /* Account the message is for, or empty when it is node-wide. */
    char recipient[25];
    char kind[12];
    char direction[10];
    char status[MESH_STORAGE_STATUS_MAX];
    char name[MESH_STORAGE_NAME_MAX];
    char text[MESH_STORAGE_TEXT_MAX];
} mesh_storage_message_t;

typedef struct {
    char code[24];
    char detail[80];
} mesh_storage_diag_t;

typedef struct {
    bool mounted;
    bool writable;
    bool persistence_gap;
    uint32_t dropped_message_events;
    uint32_t dropped_diag_events;
    uint32_t write_errors;
    uint32_t recovered_count;
    uint32_t recovered_skipped;
    uint32_t queued_events;
    uint32_t inflight_events;
    uint32_t persisted_events;
    uint32_t failed_events;
    uint64_t free_bytes;
    char state[24];
} mesh_storage_status_t;

typedef enum { MESH_STORAGE_TEST_QUICK, MESH_STORAGE_TEST_FULL } mesh_storage_test_mode_t;
typedef struct {
    char name[20], result[8], detail[MESH_STORAGE_TEST_DETAIL];
    uint32_t duration_ms;
} mesh_storage_test_step_t;
typedef struct {
    char state[16], mode[8], result[16], summary[MESH_STORAGE_TEST_SUMMARY], hint[MESH_STORAGE_TEST_HINT];
    uint32_t test_id, progress, total_steps, write_kbps, read_kbps;
    uint64_t card_bytes, fs_total_bytes, fs_free_bytes;
    uint32_t negotiated_clock_khz, cluster_bytes;
    char card_type[8], product_name[8], filesystem[8];
    uint32_t step_count;
    mesh_storage_test_step_t steps[MESH_STORAGE_TEST_STEPS];
} mesh_storage_test_status_t;

esp_err_t mesh_storage_init(uint32_t boot_id);
void mesh_storage_status(mesh_storage_status_t *out);
esp_err_t mesh_storage_test_start(mesh_storage_test_mode_t mode, uint32_t *test_id, uint32_t *retry_after_s);
void mesh_storage_test_status(mesh_storage_test_status_t *out);
esp_err_t mesh_storage_factory_clear(uint32_t timeout_ms);
bool mesh_storage_submit_message_event(const mesh_storage_message_t *event);
bool mesh_storage_submit_diag_event(const mesh_storage_diag_t *event);
size_t mesh_storage_recent_diagnostics(mesh_storage_diag_t *out, size_t capacity);
bool mesh_storage_load_recent(mesh_storage_message_t *out, uint32_t timeout_ms);
void mesh_storage_ack_recovery(const mesh_storage_message_t *record);
void mesh_storage_defer_recovery(const mesh_storage_message_t *record);
esp_err_t mesh_storage_flush(uint32_t timeout_ms);
/* shortcut: encrypted backup/restore is V3 and not implemented; always fails. */
esp_err_t mesh_storage_backup(uint32_t *records, uint32_t timeout_ms);
esp_err_t mesh_storage_restore(uint32_t *records, uint32_t timeout_ms);
esp_err_t mesh_storage_clear_gap(uint32_t timeout_ms);
void mesh_storage_deinit(void);

/* Pure helpers, also used by the host test target. Buffer size includes CRC and newline. */
uint32_t mesh_storage_crc32(const uint8_t *data, size_t length);
bool mesh_storage_serialize(const mesh_storage_message_t *event, uint32_t boot_id,
                            uint32_t seq, uint64_t t_us, char *out, size_t capacity,
                            size_t *out_length);
bool mesh_storage_parse(const char *line, size_t length, mesh_storage_message_t *out,
                       uint32_t *boot_id, uint32_t *seq, uint64_t *t_us);
bool mesh_storage_reset_entry_valid(const char *name);

#endif
