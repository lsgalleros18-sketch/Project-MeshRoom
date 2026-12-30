#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "mesh_identity.h"

int main(void)
{
    mesh_identity_table_t table;
    mesh_identity_init(&table);

    /* Nothing is addressable before a node announces an account. */
    char user[MESH_V3_MAX_TO_BYTES + 1];
    bool verified = true;
    assert(!mesh_identity_node(&table, "alice", 1234, 0));
    assert(!mesh_identity_user(&table, 1234, 0, NULL, user, sizeof user));

    /* An unsigned record is kept for display but never used for addressing. */
    assert(mesh_identity_observe(&table, 1234, "alice", 5, false, 1000));
    assert(!mesh_identity_node(&table, "alice", 1234, 1000));
    assert(mesh_identity_user(&table, 1234, 1000, &verified, user, sizeof user));
    assert(!verified && !strcmp(user, "alice"));

    /* A verified record refreshes the same entry and makes it addressable. */
    assert(mesh_identity_observe(&table, 1234, "alice", 5, true, 2000));
    unsigned used = 0;
    for (unsigned i = 0; i < MESH_IDENTITY_LIMIT; ++i) used += table.entries[i].used ? 1u : 0u;
    assert(used == 1);
    assert(mesh_identity_node(&table, "alice", 1234, 2000));
    assert(!mesh_identity_node(&table, "alice", 9999, 2000));

    /* Beyond the TTL the binding is ignored, so a node that stops announcing
     * stops being addressable by account name. */
    uint32_t stale = 2000 + MESH_IDENTITY_TTL_MS + 1;
    assert(!mesh_identity_node(&table, "alice", 1234, stale));
    assert(!mesh_identity_user(&table, 1234, stale, NULL, user, sizeof user));

    /* The same username on two nodes: both pairs are addressable and each
     * lookup matches the node it names, never the newest one globally. */
    assert(mesh_identity_observe(&table, 5678, "alice", 5, true, 2000));
    assert(mesh_identity_node(&table, "alice", 1234, 2000));
    assert(mesh_identity_node(&table, "alice", 5678, 2000));
    mesh_identity_account_t accounts[MESH_IDENTITY_LIMIT];
    size_t count = mesh_identity_accounts(&table, 2000, accounts, MESH_IDENTITY_LIMIT);
    assert(count == 2);
    bool saw_1234 = false, saw_5678 = false;
    for (size_t i = 0; i < count; ++i) {
        assert(!strcmp(accounts[i].user, "alice"));
        if (accounts[i].node == 1234) saw_1234 = true;
        if (accounts[i].node == 5678) saw_5678 = true;
    }
    assert(saw_1234 && saw_5678);

    /* A failed/unverified record cannot remove an existing verified entry. */
    assert(!mesh_identity_observe(&table, 5678, "alice", 5, false, 2000));
    assert(mesh_identity_node(&table, "alice", 5678, 2000));
    assert(mesh_identity_node(&table, "alice", 1234, 2000));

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
    assert(mesh_identity_node(&full, "newcomer", 9999, 500));
    assert(!mesh_identity_node(&full, "u0", 10, 500));   /* oldest was evicted */
    assert(mesh_identity_node(&full, "u1", 11, 500));

    return 0;
}
