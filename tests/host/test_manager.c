#include "mesh_manager.h"
#include <assert.h>
#include <string.h>

int main(void)
{
    mesh_manager_t manager;
    mesh_manager_init(&manager, UINT32_MAX);
    manager.pending[0].state = MESH_SLOT_PENDING; manager.pending[0].message_id = 1;
    assert(mesh_manager_broadcast_id(&manager) == 2);
    mesh_manager_init(&manager, UINT32_MAX);
    assert(mesh_manager_broadcast_id(&manager) == 1);
    mesh_manager_init(&manager, 100);
    const uint8_t body[] = {'o','k'};
    uint32_t unchanged_counter = manager.next_id, id = 0;
    assert(mesh_manager_reserve(&manager, "1", "2", body, (size_t)MESH_MAX_PAYLOAD + 1, &id) < 0);
    assert(manager.next_id == unchanged_counter);
    int slot = mesh_manager_reserve(&manager, "1", "2", body, sizeof(body), &id);
    assert(slot >= 0 && manager.pending[slot].state == MESH_SLOT_RESERVED && manager.pending[slot].message_id == id);
    assert((size_t)manager.pending[slot].payload_length == sizeof(body) && memcmp(manager.pending[slot].payload, body, sizeof(body)) == 0);
    assert(manager.pending[slot].retry_count == 0);
    mesh_manager_release(&manager, (size_t)slot); /* queue insertion rollback */
    assert(manager.pending[slot].state == MESH_SLOT_FREE);
    slot = mesh_manager_reserve(&manager, "1", "2", body, sizeof(body), &id);
    manager.pending[slot].local_handle = 0xABCDEF01U;
    mesh_manager_commit(&manager, (size_t)slot);
    assert(manager.pending[slot].state == MESH_SLOT_QUEUED);
    mesh_manager_tx_done(&manager, id, 1234);
    assert(manager.pending[slot].state == MESH_SLOT_PENDING && manager.pending[slot].tx_done_timestamp_ms == 1234);

    mesh_packet_t ack = {.type=MESH_TYPE_ACK, .message_id=id};
    (void)strcpy(ack.source, "3"); (void)strcpy(ack.destination, "1");
    assert(!mesh_manager_ack(&manager, "1", &ack, NULL));
    (void)strcpy(ack.source, "2"); ack.message_id++;
    assert(!mesh_manager_ack(&manager, "1", &ack, NULL));
    ack.message_id=id;
    assert(!mesh_manager_ack(&manager, "4", &ack, NULL));
    (void)strcpy(ack.destination, "4");
    assert(!mesh_manager_ack(&manager, "1", &ack, NULL));
    (void)strcpy(ack.destination, "1");
    uint32_t local_handle = 0;
    assert(mesh_manager_ack(&manager, "1", &ack, &local_handle) && local_handle == 0xABCDEF01U);
    assert(manager.pending[slot].state == MESH_SLOT_FREE);
    assert(!mesh_manager_ack(&manager, "1", &ack, NULL));

    assert(mesh_manager_reserve(&manager, "1", "*", body, sizeof(body), &id) < 0);
    mesh_manager_init(&manager, 100);
    for (size_t i = 0; i < (size_t)MESH_PENDING_CAPACITY; ++i) {
        int reserved = mesh_manager_reserve(&manager, "1", "2", body, sizeof(body), &id);
        assert(reserved >= 0); mesh_manager_commit(&manager, (size_t)reserved);
    }
    unchanged_counter = manager.next_id;
    assert(mesh_manager_reserve(&manager, "1", "2", body, sizeof(body), &id) == -2);
    assert(manager.next_id == unchanged_counter);

    mesh_duplicate_cache_t cache = {0};
    assert(!mesh_duplicate_seen(&cache, "1", 7));
    mesh_duplicate_decision_t decision = mesh_duplicate_decide(&cache, "1", 7, false);
    assert(decision.deliver && decision.acknowledge && !decision.duplicate);
    /* No insertion models failed application acceptance. */
    assert(mesh_duplicate_decide(&cache, "1", 7, false).deliver);
    mesh_duplicate_add(&cache, "1", 7);
    assert(mesh_duplicate_seen(&cache, "1", 7));
    decision = mesh_duplicate_decide(&cache, "1", 7, false);
    assert(!decision.deliver && decision.acknowledge && decision.duplicate);
    decision = mesh_duplicate_decide(&cache, "1", 8, true);
    assert(decision.deliver && !decision.acknowledge);
    mesh_duplicate_add(&cache, "1", 8);
    decision = mesh_duplicate_decide(&cache, "1", 8, true);
    assert(!decision.deliver && !decision.acknowledge && decision.duplicate);
    for (uint32_t i = 0; i < (uint32_t)MESH_DUPLICATE_CAPACITY; ++i)
        mesh_duplicate_add(&cache, "2", 100 + i);
    assert(!mesh_duplicate_seen(&cache, "1", 7));

    uint8_t ack_attempts = 0;
    for (unsigned i = 0; i < MESH_ACK_PRIORITY_BURST; ++i) {
        assert(mesh_tx_select(true, true, ack_attempts) == MESH_TX_ACK);
        ack_attempts = mesh_tx_attempt_completed(MESH_TX_ACK, ack_attempts); /* Failed attempts count too. */
    }
    assert(mesh_tx_select(true, true, ack_attempts) == MESH_TX_DATA);
    ack_attempts = mesh_tx_attempt_completed(MESH_TX_DATA, ack_attempts);
    assert(ack_attempts == 0 && mesh_tx_select(true, true, ack_attempts) == MESH_TX_ACK);
    assert(mesh_tx_select(false, true, MESH_ACK_PRIORITY_BURST) == MESH_TX_ACK);
    assert(mesh_tx_select(false, false, 0) == MESH_TX_NONE);
    return 0;
}


