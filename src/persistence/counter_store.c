#include "persistence/counter_store.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mesh_filter.h"
#include "nvs.h"

static mesh_counter_block_t s_seq_block;
static mesh_counter_block_t s_nonce_block;
/* Route records carry their own persistent sequence, separate from frame ids. */
static mesh_counter_block_t s_route_seq_block;
static SemaphoreHandle_t s_counter_mutex;

void counter_store_init(void)
{
    if (!s_counter_mutex) s_counter_mutex = xSemaphoreCreateMutex();
}

/* A 256-value block is reserved in NVS before use, so a reboot can only skip
 * the unused tail of its block and never hands out a value twice. */
static uint64_t take_counter(mesh_counter_block_t *block, const char *nvs_key)
{
    uint64_t value = 0;
    if (!block || !nvs_key || !s_counter_mutex) return 0;
    xSemaphoreTake(s_counter_mutex, portMAX_DELAY);
    if (!mesh_counter_block_take(block, &value)) {
        nvs_handle_t h;
        uint64_t stored = block->limit;
        if (nvs_open("meshroom", NVS_READWRITE, &h) == ESP_OK) {
            (void)nvs_get_u64(h, nvs_key, &stored);
            mesh_counter_block_init(block, stored);
            (void)nvs_set_u64(h, nvs_key, mesh_counter_block_persist(block));
            (void)nvs_commit(h);
            nvs_close(h);
        }
        if (!mesh_counter_block_take(block, &value)) value = 0;
    }
    xSemaphoreGive(s_counter_mutex);
    return value;
}

uint64_t next_seq(void) { return take_counter(&s_seq_block, "seq_next"); }
uint64_t next_nonce(void) { return take_counter(&s_nonce_block, "nonce_next"); }
uint64_t next_route_seq(void) { return take_counter(&s_route_seq_block, "rt_seq"); }

void counter_store_load(void)
{
    nvs_handle_t h;
    if (nvs_open("meshroom", NVS_READWRITE, &h) != ESP_OK) return;
    uint64_t seq = 0, nonce = 0, route_seq = 0;
    (void)nvs_get_u64(h, "seq_next", &seq);
    (void)nvs_get_u64(h, "nonce_next", &nonce);
    if (seq == 0) seq = 1;
    if (nonce == 0) nonce = 1;
    mesh_counter_block_init(&s_seq_block, seq);
    mesh_counter_block_init(&s_nonce_block, nonce);
    (void)nvs_set_u64(h, "seq_next", mesh_counter_block_persist(&s_seq_block));
    (void)nvs_set_u64(h, "nonce_next", mesh_counter_block_persist(&s_nonce_block));
    (void)nvs_get_u64(h, "rt_seq", &route_seq);
    if (route_seq == 0) route_seq = 1;
    mesh_counter_block_init(&s_route_seq_block, route_seq);
    (void)nvs_set_u64(h, "rt_seq", mesh_counter_block_persist(&s_route_seq_block));
    (void)nvs_commit(h);
    nvs_close(h);
}
