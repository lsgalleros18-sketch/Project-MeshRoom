#include "persistence/counter_store.h"

#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mesh_filter.h"
#include "nvs.h"

#define NVS_NS "meshroom"
#define SEQ_KEY "seq_next"
#define NONCE_KEY "nonce_next"
#define ROUTE_KEY "rt_seq"
#define PREFIX_KEY "nonce_prefix"

static mesh_counter_block_t s_seq_block;
static mesh_counter_block_t s_nonce_block;
/* Route records carry their own persistent sequence, separate from frame ids. */
static mesh_counter_block_t s_route_seq_block;
/* Highest value issued since boot, so a stale NVS value can never rewind a block. */
static uint64_t s_seq_high, s_nonce_high, s_route_high;
static bool s_ready;
static SemaphoreHandle_t s_counter_mutex;

void counter_store_init(void)
{
    if (!s_counter_mutex) s_counter_mutex = xSemaphoreCreateMutex();
    s_seq_block = (mesh_counter_block_t){0};
    s_nonce_block = (mesh_counter_block_t){0};
    s_route_seq_block = (mesh_counter_block_t){0};
    s_seq_high = s_nonce_high = s_route_high = 0;
    s_ready = false;
}

/* Only NOT_FOUND means a fresh counter. Zero is treated as a fresh start
 * (a zero nonce_next also rotates the prefix), never as permission to hand
 * out 0. */
static esp_err_t read_stored(nvs_handle_t h, const char *key, uint64_t *stored,
                             bool *missing)
{
    esp_err_t e = nvs_get_u64(h, key, stored);
    if (e == ESP_ERR_NVS_NOT_FOUND) {
        *stored = 1;
        if (missing) *missing = true;
        return ESP_OK;
    }
    if (e != ESP_OK) return e;
    if (*stored == 0) {
        *stored = 1;
        if (missing) *missing = true;
    }
    return ESP_OK;
}

static bool above_issued(uint64_t *stored, uint64_t highest)
{
    if (highest >= *stored) {
        if (highest == UINT64_MAX) return false;
        *stored = highest + 1;
    }
    return true;
}

/* A 256-value block is reserved in NVS before use, so a reboot can only skip
 * the unused tail of its block and never hands out a value twice. On any NVS
 * failure the block stays empty and the caller gets 0. */
static uint64_t take_counter(mesh_counter_block_t *block, const char *nvs_key,
                             uint64_t *highest)
{
    uint64_t value = 0;
    if (!block || !nvs_key || !s_counter_mutex || !s_ready) return 0;
    xSemaphoreTake(s_counter_mutex, portMAX_DELAY);
    if (!mesh_counter_block_take(block, &value)) {
        nvs_handle_t h;
        if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
            xSemaphoreGive(s_counter_mutex);
            return 0;
        }
        uint64_t stored = 0;
        esp_err_t e = read_stored(h, nvs_key, &stored, NULL);
        if (e == ESP_OK && above_issued(&stored, *highest)) {
            mesh_counter_block_init(block, stored);
            e = nvs_set_u64(h, nvs_key, mesh_counter_block_persist(block));
            if (e == ESP_OK) e = nvs_commit(h);
        }
        nvs_close(h);
        if (e != ESP_OK || !mesh_counter_block_take(block, &value)) {
            block->next = block->limit;   /* leave the block unusable */
            xSemaphoreGive(s_counter_mutex);
            return 0;
        }
    }
    if (value > *highest) *highest = value;
    xSemaphoreGive(s_counter_mutex);
    return value;
}

uint64_t next_seq(void) { return take_counter(&s_seq_block, SEQ_KEY, &s_seq_high); }
uint64_t next_nonce(void) { return take_counter(&s_nonce_block, NONCE_KEY, &s_nonce_high); }
uint64_t next_route_seq(void) { return take_counter(&s_route_seq_block, ROUTE_KEY, &s_route_high); }

esp_err_t counter_store_load(uint32_t *nonce_prefix_out)
{
    if (nonce_prefix_out) *nonce_prefix_out = 0;
    nvs_handle_t h;
    esp_err_t e = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (e != ESP_OK) return e;

    uint32_t prefix = 0;
    bool prefix_new = false, nonce_missing = false;
    e = nvs_get_u32(h, PREFIX_KEY, &prefix);
    if (e == ESP_ERR_NVS_NOT_FOUND) { prefix_new = true; e = ESP_OK; }
    else if (e != ESP_OK) { nvs_close(h); return e; }
    else if (prefix == 0) prefix_new = true;

    uint64_t seq = 0, nonce = 0, route = 0;
    if (e == ESP_OK) e = read_stored(h, NONCE_KEY, &nonce, &nonce_missing);
    if (e == ESP_OK) e = read_stored(h, SEQ_KEY, &seq, NULL);
    if (e == ESP_OK) e = read_stored(h, ROUTE_KEY, &route, NULL);
    if (e == ESP_OK && !above_issued(&seq, s_seq_high)) e = ESP_ERR_INVALID_STATE;
    if (e == ESP_OK && !above_issued(&nonce, s_nonce_high)) e = ESP_ERR_INVALID_STATE;
    if (e == ESP_OK && !above_issued(&route, s_route_high)) e = ESP_ERR_INVALID_STATE;

    /* A missing prefix or a missing nonce_next gets a new random prefix, so a
     * factory reset never reuses a (key, nonce) pair under the same node id. */
    if (e == ESP_OK && (prefix_new || nonce_missing)) {
        do esp_fill_random(&prefix, sizeof prefix); while (prefix == 0);
        prefix_new = true;
    }
    if (e == ESP_OK) {
        mesh_counter_block_init(&s_seq_block, seq);
        mesh_counter_block_init(&s_nonce_block, nonce);
        mesh_counter_block_init(&s_route_seq_block, route);
        e = nvs_set_u64(h, SEQ_KEY, mesh_counter_block_persist(&s_seq_block));
        if (e == ESP_OK) e = nvs_set_u64(h, NONCE_KEY, mesh_counter_block_persist(&s_nonce_block));
        if (e == ESP_OK) e = nvs_set_u64(h, ROUTE_KEY, mesh_counter_block_persist(&s_route_seq_block));
        if (e == ESP_OK && prefix_new) e = nvs_set_u32(h, PREFIX_KEY, prefix);
        if (e == ESP_OK) e = nvs_commit(h);
    }
    nvs_close(h);
    if (e != ESP_OK) {
        s_seq_block = (mesh_counter_block_t){0};
        s_nonce_block = (mesh_counter_block_t){0};
        s_route_seq_block = (mesh_counter_block_t){0};
        s_ready = false;
    } else {
        s_ready = true;
        if (nonce_prefix_out) *nonce_prefix_out = prefix;
    }
    return e;
}
