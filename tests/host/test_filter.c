#include "mesh_filter.h"
#include <assert.h>

static void test_dedup(void)
{
    mesh_dedup_entry_t storage[4];
    mesh_dedup_cache_t cache;
    mesh_dedup_init(&cache, storage, 4);

    assert(mesh_dedup_observe(&cache, 1, 100, 0));
    assert(!mesh_dedup_observe(&cache, 1, 100, 0));
    assert(mesh_dedup_observe(&cache, 1, 101, 0));
    /* distinct origins are distinct messages */
    assert(mesh_dedup_observe(&cache, 2, 100, 0));

    /* still inside the 10-minute window, then expired one millisecond later */
    assert(!mesh_dedup_observe(&cache, 1, 100, MESH_DEDUP_EXPIRY_MS - 1));
    assert(mesh_dedup_observe(&cache, 1, 100, MESH_DEDUP_EXPIRY_MS));

    /* the millisecond clock wraps; expiry compares the unsigned difference */
    mesh_dedup_init(&cache, storage, 4);
    assert(mesh_dedup_observe(&cache, 3, 1, UINT32_C(0xFFFFFF00)));
    assert(!mesh_dedup_observe(&cache, 3, 1, UINT32_C(0x00000064)));
    assert(mesh_dedup_observe(&cache, 3, 1, UINT32_C(0x00000064) + MESH_DEDUP_EXPIRY_MS));

    /* node 0 is not a message identity: never recorded, reported as new */
    mesh_dedup_init(&cache, storage, 4);
    assert(mesh_dedup_observe(&cache, 0, 7, 0));

    /* a full cache stays bounded and keeps accepting distinct messages */
    mesh_dedup_entry_t small[2];
    mesh_dedup_init(&cache, small, 2);
    assert(mesh_dedup_observe(&cache, 4, 1, 0));
    assert(mesh_dedup_observe(&cache, 4, 2, 0));
    assert(mesh_dedup_observe(&cache, 4, 3, 0));
    assert(!mesh_dedup_observe(&cache, 4, 2, 0));
    assert(!mesh_dedup_observe(&cache, 4, 3, 0));

    assert(MESH_DEDUP_LIMIT == 8192);
    mesh_dedup_init(NULL, storage, 4);
    mesh_dedup_init(&cache, NULL, 4);
    assert(mesh_dedup_observe(&cache, 1, 1, 0));
}

static void test_replay(void)
{
    static mesh_replay_table_t table;
    mesh_replay_init(&table);
    assert(MESH_REPLAY_WINDOW_SIZE == 64);

    assert(mesh_replay_observe(&table, 7, 0x11, 0) == MESH_REPLAY_ACCEPT);
    assert(mesh_replay_observe(&table, 7, 0x11, 0) == MESH_REPLAY_DUPLICATE);
    assert(mesh_replay_observe(&table, 7, 0x11, 1) == MESH_REPLAY_ACCEPT);
    assert(mesh_replay_observe(&table, 7, 0x11, 0) == MESH_REPLAY_DUPLICATE);
    assert(mesh_replay_observe(&table, 7, 0x11, 5) == MESH_REPLAY_ACCEPT);
    assert(mesh_replay_observe(&table, 7, 0x11, 3) == MESH_REPLAY_ACCEPT);
    assert(mesh_replay_observe(&table, 7, 0x11, 3) == MESH_REPLAY_DUPLICATE);
    assert(mesh_replay_observe(&table, 7, 0x11, 4) == MESH_REPLAY_ACCEPT);
    assert(mesh_replay_observe(&table, 7, 0x11, 5) == MESH_REPLAY_DUPLICATE);

    /* 63 behind is inside the window, 64 behind is stale */
    assert(mesh_replay_observe(&table, 8, 0x11, 100) == MESH_REPLAY_ACCEPT);
    assert(mesh_replay_observe(&table, 8, 0x11, 37) == MESH_REPLAY_ACCEPT);
    assert(mesh_replay_observe(&table, 8, 0x11, 37) == MESH_REPLAY_DUPLICATE);
    assert(mesh_replay_observe(&table, 8, 0x11, 36) == MESH_REPLAY_STALE);

    /* a large forward jump discards the old bitmap instead of shifting it */
    assert(mesh_replay_observe(&table, 9, 0x11, 0) == MESH_REPLAY_ACCEPT);
    assert(mesh_replay_observe(&table, 9, 0x11, 1000) == MESH_REPLAY_ACCEPT);
    assert(mesh_replay_observe(&table, 9, 0x11, 999) == MESH_REPLAY_ACCEPT);
    assert(mesh_replay_observe(&table, 9, 0x11, 0) == MESH_REPLAY_STALE);

    /* windows are per transmitter */
    assert(mesh_replay_observe(&table, 10, 0x11, 0) == MESH_REPLAY_ACCEPT);
    assert(mesh_replay_observe(&table, 7, 0x11, 6) == MESH_REPLAY_ACCEPT);

    /* A new nonce prefix from the same node is a separate window: its low
     * counters are accepted while the old prefix's frames stay rejected. */
    assert(mesh_replay_observe(&table, 7, 0x22, 1) == MESH_REPLAY_ACCEPT);
    assert(mesh_replay_observe(&table, 7, 0x11, 6) == MESH_REPLAY_DUPLICATE);
    assert(mesh_replay_observe(&table, 7, 0x11, 1000) == MESH_REPLAY_ACCEPT);
    assert(mesh_replay_observe(&table, 7, 0x11, 1000) == MESH_REPLAY_DUPLICATE);

    /* an invalid transmitter ID is never accepted */
    assert(mesh_replay_observe(&table, 0, 0x11, 1) == MESH_REPLAY_STALE);
    assert(mesh_replay_observe(NULL, 1, 0x11, 1) == MESH_REPLAY_STALE);

    /* the table is bounded, and an evicted transmitter starts a new window */
    mesh_replay_init(&table);
    for (uint16_t node = 1; node <= MESH_NODE_LIMIT; node++)
    {
        assert(mesh_replay_observe(&table, node, 0x11, 0) == MESH_REPLAY_ACCEPT);
        assert(mesh_replay_observe(&table, node, 0x11, 5) == MESH_REPLAY_ACCEPT);
    }
    assert(mesh_replay_observe(&table, MESH_NODE_LIMIT + 1, 0x11, 0) == MESH_REPLAY_ACCEPT);
    assert(mesh_replay_observe(&table, 1, 0x11, 5) == MESH_REPLAY_ACCEPT);
}

static void test_counter_block(void)
{
    mesh_counter_block_t block;
    uint64_t value = 0;
    assert(MESH_COUNTER_BLOCK_SIZE == 256);

    mesh_counter_block_init(&block, 256);
    assert(mesh_counter_block_persist(&block) == 512);
    assert(mesh_counter_block_take(&block, &value) && value == 256);
    assert(mesh_counter_block_take(&block, &value) && value == 257);
    for (uint64_t i = 258; i < 512; i++)
    {
        assert(mesh_counter_block_take(&block, &value) && value == i);
    }
    /* the block is spent and never wraps into the next one */
    assert(!mesh_counter_block_take(&block, &value));

    /* a restart resumes at the persisted limit, skipping the unused tail */
    mesh_counter_block_init(&block, mesh_counter_block_persist(&block));
    assert(mesh_counter_block_take(&block, &value) && value == 512);

    /* near the end of the range the block is clamped and never wraps */
    mesh_counter_block_init(&block, UINT64_MAX - 2);
    assert(mesh_counter_block_persist(&block) == UINT64_MAX);
    assert(mesh_counter_block_take(&block, &value) && value == UINT64_MAX - 2);
    assert(mesh_counter_block_take(&block, &value) && value == UINT64_MAX - 1);
    assert(!mesh_counter_block_take(&block, &value));

    mesh_counter_block_init(&block, UINT64_MAX);
    assert(!mesh_counter_block_take(&block, &value));
    assert(!mesh_counter_block_take(NULL, &value));
    assert(!mesh_counter_block_take(&block, NULL));
    assert(mesh_counter_block_persist(NULL) == 0);
}

static void test_replay_store(void)
{
    mesh_replay_table_t t, loaded;
    mesh_replay_init(&t);
    assert(mesh_replay_observe(&t, 42, 0xABCD1234u, 100) == MESH_REPLAY_ACCEPT);
    uint8_t blob[MESH_REPLAY_BLOB_SIZE];
    size_t n = mesh_replay_table_store(&t, blob, sizeof blob);
    assert(n == MESH_REPLAY_BLOB_SIZE);
    assert(blob[3] == '2');
    assert(mesh_replay_table_load(&loaded, blob, n));
    assert(mesh_replay_observe(&loaded, 42, 0xABCD1234u, 100) == MESH_REPLAY_DUPLICATE);
    assert(mesh_replay_observe(&loaded, 42, 0xABCD1234u, 101) == MESH_REPLAY_ACCEPT);
    /* A blob from the old tx_node-only format is refused. */
    blob[3] = '1';
    assert(!mesh_replay_table_load(&loaded, blob, n));
    blob[3] = '2';
    assert(!mesh_replay_table_store(&t, blob, 4));
    blob[0] = 0;
    assert(!mesh_replay_table_load(&loaded, blob, n));
}

int main(void)
{
    test_dedup();
    test_replay();
    test_replay_store();
    test_counter_block();
    return 0;
}
