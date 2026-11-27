#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "mesh_identity.h"

int main(void)
{
    mesh_identity_table_t table;
    mesh_identity_init(&table);

    /* Nothing is addressable before a node announces an account. */
    uint16_t node = 0;
    char user[MESH_V3_MAX_TO_BYTES + 1];
    bool verified = true;
    assert(!mesh_identity_node(&table, "alice", 0, &node));
    assert(!mesh_identity_user(&table, 1234, 0, NULL, user, sizeof user));

    /* An unsigned record is kept for display but never used for addressing. */
    assert(mesh_identity_observe(&table, 1234, "alice", 5, false, 1000));
    assert(!mesh_identity_node(&table, "alice", 1000, &node));
    assert(mesh_identity_user(&table, 1234, 1000, &verified, user, sizeof user));
    assert(!verified && !strcmp(user, "alice"));

    /* A verified record refreshes the same entry and makes it addressable. */
    assert(mesh_identity_observe(&table, 1234, "alice", 5, true, 2000));
    unsigned used = 0;
    for (unsigned i = 0; i < MESH_IDENTITY_LIMIT; ++i) used += table.entries[i].used ? 1u : 0u;
    assert(used == 1);
    assert(mesh_identity_node(&table, "alice", 2000, &node) && node == 1234);

    /* Beyond the TTL the binding is ignored, so a node that stops announcing
     * stops being addressable by account name. */
    uint32_t stale = 2000 + MESH_IDENTITY_TTL_MS + 1;
    assert(!mesh_identity_node(&table, "alice", stale, &node));
    assert(!mesh_identity_user(&table, 1234, stale, NULL, user, sizeof user));

    /* The newest announcement wins when an account moves to another node. */
    assert(mesh_identity_observe(&table, 5678, "alice", 5, true, stale));
    assert(mesh_identity_node(&table, "alice", stale, &node) && node == 5678);

    /* A later unsigned record drops the verification again. */
    assert(mesh_identity_observe(&table, 5678, "alice", 5, false, stale + 1));
    assert(!mesh_identity_node(&table, "alice", stale + 1, &node));

    /* Malformed announcements are refused, never stored. */
    assert(!mesh_identity_observe(&table, 0, "bob", 3, true, stale));
    assert(!mesh_identity_observe(&table, 1234, "", 0, true, stale));
    assert(!mesh_identity_observe(&table, 1234, "012345678901234567890234", 24, true, stale));
    assert(!mesh_identity_observe(NULL, 1234, "bob", 3, true, stale));

    /* A full table of live bindings replaces the least recently heard one. */
    mesh_identity_table_t full;
    mesh_identity_init(&full);
    for (unsigned i = 0; i < MESH_IDENTITY_LIMIT; ++i) {
        char name[8];
        snprintf(name, sizeof name, "u%u", i);
        assert(mesh_identity_observe(&full, (uint16_t)(10 + i), name, strlen(name), true, 100 + i));
    }
    assert(mesh_identity_observe(&full, 9999, "newcomer", 8, true, 500));
    assert(mesh_identity_node(&full, "newcomer", 500, &node) && node == 9999);
    assert(!mesh_identity_node(&full, "u0", 500, &node));   /* oldest was evicted */
    assert(mesh_identity_node(&full, "u1", 500, &node) && node == 11);

    return 0;
}
