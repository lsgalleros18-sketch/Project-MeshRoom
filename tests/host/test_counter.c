#include <assert.h>
#include <stdio.h>

#include "nvs.h"
#include "persistence/counter_store.h"

/* Every counter must fail closed: a failed NVS open, get, set or commit must
 * return 0 and must never let the next block repeat a value already issued. */
static void fresh_boot(void)
{
    counter_store_init();
    assert(counter_store_load() == ESP_OK);
}

static void test_load_failures(void)
{
    host_nvs_reset();
    counter_store_init();
    host_nvs.fail_open = 1;
    assert(counter_store_load() != ESP_OK);
    assert(next_seq() == 0);
    host_nvs.fail_open = 0;

    host_nvs_reset();
    counter_store_init();
    host_nvs.fail_get = 1;
    assert(counter_store_load() != ESP_OK);
    host_nvs.fail_get = 0;
    assert(next_seq() == 0);

    host_nvs_reset();
    counter_store_init();
    host_nvs.fail_set = 1;
    assert(counter_store_load() != ESP_OK);
    host_nvs.fail_set = 0;
    assert(next_seq() == 0);

    host_nvs_reset();
    counter_store_init();
    host_nvs.fail_commit = 1;
    assert(counter_store_load() != ESP_OK);
    host_nvs.fail_commit = 0;
    assert(next_seq() == 0);
}

static void check_counter(uint64_t (*next)(void))
{
    uint64_t seen[300];
    host_nvs_reset();
    fresh_boot();
    for (int i = 0; i < 256; ++i) {
        uint64_t v = next();
        assert(v != 0);
        seen[i] = v;
    }
    /* The block is spent. A failed set, commit or get returns 0 and leaves the
     * block empty; no value from the spent block can come back. */
    for (int mode = 0; mode < 3; ++mode) {
        if (mode == 0) host_nvs.fail_set = 1;
        if (mode == 1) host_nvs.fail_commit = 1;
        if (mode == 2) host_nvs.fail_get = 1;
        uint64_t refused = next();
        assert(refused == 0);
        host_nvs.fail_set = host_nvs.fail_commit = host_nvs.fail_get = 0;
    }
    /* After the failed attempts the counter continues past the last value. */
    uint64_t last = seen[255];
    for (int i = 256; i < 300; ++i) {
        uint64_t v = next();
        assert(v != 0 && v > last);
        last = v;
        seen[i] = v;
    }
    for (int i = 0; i < 300; ++i)
        for (int j = i + 1; j < 300; ++j)
            assert(seen[i] != seen[j]);
}

static void test_all_counters(void)
{
    check_counter(next_seq);
    check_counter(next_nonce);
    check_counter(next_route_seq);
}

static void test_no_rewind_below_issued(void)
{
    host_nvs_reset();
    fresh_boot();
    for (int i = 0; i < 256; ++i) assert(next_seq() != 0);
    /* NVS still holds an old value below the highest value issued this boot. */
    host_nvs_put_u64("seq_next", 1);
    uint64_t v = next_seq();
    assert(v != 0 && v > 256);
}

int main(void)
{
    test_load_failures();
    test_all_counters();
    test_no_rewind_below_issued();
    puts("counter store: all checks passed");
    return 0;
}
