#include <assert.h>
#include <stdio.h>

#include "nvs.h"
#include "persistence/counter_store.h"

/* Every counter must fail closed: a failed NVS open, get, set or commit must
 * return 0 and must never let the next block repeat a value already issued. */
static uint32_t fresh_boot(void)
{
    uint32_t prefix = 0;
    counter_store_init();
    assert(counter_store_load(&prefix) == ESP_OK);
    assert(prefix != 0);
    return prefix;
}

static void test_load_failures(void)
{
    uint32_t prefix = 99;
    host_nvs_reset();
    counter_store_init();
    host_nvs.fail_open = 1;
    assert(counter_store_load(&prefix) != ESP_OK && prefix == 0);
    assert(next_seq() == 0);
    host_nvs.fail_open = 0;

    host_nvs_reset();
    counter_store_init();
    host_nvs.fail_get = 1;
    assert(counter_store_load(&prefix) != ESP_OK && prefix == 0);
    host_nvs.fail_get = 0;
    assert(next_seq() == 0);

    host_nvs_reset();
    counter_store_init();
    host_nvs.fail_set = 1;
    assert(counter_store_load(&prefix) != ESP_OK && prefix == 0);
    host_nvs.fail_set = 0;
    assert(next_seq() == 0);

    host_nvs_reset();
    counter_store_init();
    host_nvs.fail_commit = 1;
    assert(counter_store_load(&prefix) != ESP_OK && prefix == 0);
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

static void test_nonce_prefix(void)
{
    host_nvs_reset();
    uint32_t first = fresh_boot();
    assert(host_nvs_has("nonce_prefix") && host_nvs_has("nonce_next"));

    /* A normal reboot keeps the stored prefix and continues the counter. */
    uint32_t same = fresh_boot();
    assert(same == first);
    assert(next_nonce() != 0);

    /* A factory reset erases NVS: the new boot gets a different prefix. */
    host_nvs_reset();
    uint32_t after_reset = fresh_boot();
    assert(after_reset != first);

    /* A missing nonce_next also forces a new prefix, even if one is stored. */
    host_nvs_erase("nonce_next");
    uint32_t missing_nonce = fresh_boot();
    assert(missing_nonce != after_reset && host_nvs_has("nonce_next"));

    /* A missing prefix with a stored nonce_next does the same. */
    host_nvs_erase("nonce_prefix");
    uint32_t missing_prefix = fresh_boot();
    assert(missing_prefix != missing_nonce && host_nvs_has("nonce_prefix"));

    /* A stored zero nonce_next is corruption: rotate the prefix instead of
     * restarting the nonce under the old prefix. */
    host_nvs_reset();
    uint32_t base = fresh_boot();
    host_nvs_put_u64("nonce_next", 0);
    uint32_t zeroed = fresh_boot();
    assert(zeroed != base);
    assert(next_nonce() != 0);

    /* Failure to save the new prefix or its commit keeps the radio off. */
    host_nvs_reset();
    counter_store_init();
    host_nvs.fail_set = 1;
    uint32_t prefix = 99;
    assert(counter_store_load(&prefix) != ESP_OK && prefix == 0);
    host_nvs.fail_set = 0;
    assert(next_nonce() == 0);

    host_nvs_reset();
    counter_store_init();
    host_nvs.fail_commit = 1;
    prefix = 99;
    assert(counter_store_load(&prefix) != ESP_OK && prefix == 0);
    host_nvs.fail_commit = 0;
    assert(next_nonce() == 0);
}

int main(void)
{
    test_load_failures();
    test_all_counters();
    test_no_rewind_below_issued();
    test_nonce_prefix();
    puts("counter store: all checks passed");
    return 0;
}
