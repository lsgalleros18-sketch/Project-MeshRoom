#include <assert.h>
#include <string.h>

#include "mesh_mailbox.h"

static void payload(uint8_t *out, size_t length, uint8_t seed)
{
    for (size_t i = 0; i < length; ++i) out[i] = (uint8_t)(seed + i);
}

static const mesh_mailbox_entry_t *entry_from(const mesh_mailbox_t *mailbox, uint16_t node)
{
    for (unsigned i = 0; i < MESH_MAILBOX_SLOTS; ++i)
        if (mailbox->entries[i].used && mailbox->entries[i].sender_node == node)
            return &mailbox->entries[i];
    return NULL;
}

int main(void)
{
    mesh_mailbox_t mailbox;
    mesh_mailbox_init(&mailbox);
    assert(mesh_mailbox_count(&mailbox) == 0);

    uint8_t first[8], second[8];
    payload(first, sizeof first, 1);
    payload(second, sizeof second, 2);

    /* Bad input refused. */
    assert(!mesh_mailbox_add(&mailbox, 0, "alice", 1, first, sizeof first, 1000, 0));
    assert(!mesh_mailbox_add(&mailbox, 1234, "alice", 1, first, 0, 1000, 0));
    assert(!mesh_mailbox_add(&mailbox, 1234, "alice", 1, first, MESH_V3_MAX_PAYLOAD + 1, 1000, 0));
    assert(!mesh_mailbox_add(NULL, 1234, "alice", 1, first, sizeof first, 1000, 0));

    /* Store and query. */
    assert(mesh_mailbox_add(&mailbox, 1234, "alice", 42, first, sizeof first, 1000, 0));
    assert(mesh_mailbox_has(&mailbox, 1234, 42));
    assert(!mesh_mailbox_has(&mailbox, 1234, 7));
    assert(mesh_mailbox_count(&mailbox) == 1);
    /* The stored copy and the account name survive as sent. */
    const mesh_mailbox_entry_t *stored = entry_from(&mailbox, 1234);
    assert(stored && stored->length == sizeof first);
    assert(!memcmp(stored->payload, first, sizeof first));
    assert(strcmp(stored->recipient, "alice") == 0);

    /* Duplicate ignored. */
    assert(mesh_mailbox_add(&mailbox, 1234, "alice", 42, second, sizeof second, 1000, 0));
    assert(mesh_mailbox_count(&mailbox) == 1);

    /* Expiry with a known clock. */
    mesh_mailbox_expire(&mailbox, 1000 + MESH_MAILBOX_DEFAULT_LIFETIME_MS);
    assert(!mesh_mailbox_has(&mailbox, 1234, 42));
    assert(mesh_mailbox_count(&mailbox) == 0);

    /* Unknown clock defers expiry. */
    mesh_mailbox_init(&mailbox);
    assert(mesh_mailbox_add(&mailbox, 1234, "bob", 9, first, sizeof first, 0, 1000));
    mesh_mailbox_expire(&mailbox, 5000);
    assert(mesh_mailbox_has(&mailbox, 1234, 9));

    /* Full mailbox drops the oldest. */
    mesh_mailbox_init(&mailbox);
    for (uint8_t i = 0; i < MESH_MAILBOX_SLOTS + 1; ++i) {
        payload(first, sizeof first, (uint8_t)(10 + i));
        assert(mesh_mailbox_add(&mailbox, (uint16_t)(200 + i), "x", (uint32_t)i,
                               first, sizeof first, 1000 + i, 100000));
    }
    assert(mesh_mailbox_count(&mailbox) == MESH_MAILBOX_SLOTS);
    assert(!mesh_mailbox_has(&mailbox, 200, 0));

    /* Persistence round trip. */
    mesh_mailbox_init(&mailbox);
    payload(first, sizeof first, 7);
    payload(second, sizeof second, 9);
    assert(mesh_mailbox_add(&mailbox, 1234, "alice", 1, first, sizeof first, 100, 0));
    assert(mesh_mailbox_add(&mailbox, 4321, "bob", 2, second, sizeof second, 200, 0));
    uint8_t blob[MESH_MAILBOX_BLOB_MAX];
    size_t blob_length = mesh_mailbox_serialize(&mailbox, blob, sizeof blob);
    assert(blob_length > 3);
    mesh_mailbox_t loaded;
    assert(mesh_mailbox_load(&loaded, blob, blob_length));
    assert(mesh_mailbox_count(&loaded) == 2);
    assert(mesh_mailbox_has(&loaded, 4321, 2));
    const mesh_mailbox_entry_t *reloaded = entry_from(&loaded, 4321);
    assert(reloaded && reloaded->length == sizeof second);
    assert(!memcmp(reloaded->payload, second, sizeof second));
    assert(strcmp(reloaded->recipient, "bob") == 0);

    /* Read state survives the blob. */
    for (unsigned i = 0; i < MESH_MAILBOX_SLOTS; ++i)
        if (mailbox.entries[i].used && mailbox.entries[i].sender_node == 4321)
            mailbox.entries[i].read = true;
    blob_length = mesh_mailbox_serialize(&mailbox, blob, sizeof blob);
    assert(blob_length > 3 && mesh_mailbox_load(&loaded, blob, blob_length));
    for (unsigned i = 0; i < MESH_MAILBOX_SLOTS; ++i) {
        if (loaded.entries[i].used && loaded.entries[i].sender_node == 4321) assert(loaded.entries[i].read);
        if (loaded.entries[i].used && loaded.entries[i].sender_node == 1234) assert(!loaded.entries[i].read);
    }

    /* Damaged blob loads nothing. */
    assert(!mesh_mailbox_load(&loaded, blob, blob_length - 1));
    assert(mesh_mailbox_count(&loaded) == 0);
    blob[0] = 0;
    assert(!mesh_mailbox_load(&loaded, blob, blob_length));
    assert(mesh_mailbox_serialize(&mailbox, blob, 3) == 0);

    return 0;
}
