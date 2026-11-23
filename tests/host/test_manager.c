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

    /* D1: an ACK deadline must retry, then fail and free the slot exactly once. */
    mesh_manager_init(&manager, 4242);
    slot = mesh_manager_reserve(&manager, "1", "2", body, sizeof(body), &id);
    assert(slot >= 0);
    manager.pending[slot].local_handle = 0x11223344U;
    mesh_manager_commit(&manager, (size_t)slot);
    assert(manager.pending[slot].retry_count == 1);
    mesh_manager_tx_done(&manager, id, 1000);

    mesh_expire_result_t expired[MESH_PENDING_CAPACITY];
    /* Nothing expires before the first window closes. */
    assert(mesh_manager_expire(&manager, 1000 + MESH_ACK_TIMEOUT_MS - 1, expired,
                               MESH_PENDING_CAPACITY) == (size_t)0);
    assert(manager.pending[slot].state == MESH_SLOT_PENDING);

    /* Attempt 1 times out after 2 s: re-queue, keep the slot, keep the payload. */
    assert(mesh_manager_expire(&manager, 1000 + MESH_ACK_TIMEOUT_MS, expired,
                               MESH_PENDING_CAPACITY) == (size_t)1);
    assert(expired[0].retry && expired[0].slot == (size_t)slot && expired[0].message_id == id);
    assert(expired[0].local_handle == 0x11223344U);
    assert((size_t)expired[0].payload_length == sizeof(body));
    assert(memcmp(expired[0].payload, body, sizeof(body)) == 0);
    assert(strcmp(expired[0].source, "1") == 0 && strcmp(expired[0].destination, "2") == 0);
    assert(manager.pending[slot].state == MESH_SLOT_QUEUED && manager.pending[slot].retry_count == 2);

    /* Attempt 2 times out after a further 4 s. */
    mesh_manager_tx_done(&manager, id, 3000);
    assert(mesh_manager_expire(&manager, 3000 + 4000 - 1, expired,
                               MESH_PENDING_CAPACITY) == (size_t)0);
    assert(mesh_manager_expire(&manager, 3000 + 4000, expired,
                               MESH_PENDING_CAPACITY) == (size_t)1);
    assert(expired[0].retry && manager.pending[slot].retry_count == 3);

    /* Attempt 3 is the last: fail after a further 8 s and hold no slot. */
    mesh_manager_tx_done(&manager, id, 7000);
    assert(mesh_manager_expire(&manager, 7000 + 8000 - 1, expired,
                               MESH_PENDING_CAPACITY) == (size_t)0);
    assert(mesh_manager_expire(&manager, 7000 + 8000, expired,
                               MESH_PENDING_CAPACITY) == (size_t)1);
    assert(!expired[0].retry && expired[0].local_handle == 0x11223344U);
    assert(manager.pending[slot].state == MESH_SLOT_FAILED);
    mesh_manager_release(&manager, (size_t)slot);
    assert(manager.pending[slot].state == MESH_SLOT_FREE);
    /* A released slot is never reported again. */
    assert(mesh_manager_expire(&manager, 1000000, expired, MESH_PENDING_CAPACITY) == (size_t)0);
    /* The freed slot is immediately reusable: the next send is accepted. */
    assert(mesh_manager_reserve(&manager, "1", "2", body, sizeof(body), &id) >= 0);

    /* Eight unacknowledged messages must not wedge the table once expired. */
    mesh_manager_init(&manager, 7);
    for (size_t i = 0; i < (size_t)MESH_PENDING_CAPACITY; ++i) {
        int reserved = mesh_manager_reserve(&manager, "1", "2", body, sizeof(body), &id);
        assert(reserved >= 0);
        mesh_manager_commit(&manager, (size_t)reserved);
        mesh_manager_tx_done(&manager, id, 0);
    }
    assert(mesh_manager_reserve(&manager, "1", "2", body, sizeof(body), &id) == -2);
    assert(mesh_manager_expire(&manager, MESH_ACK_TIMEOUT_MS, expired,
                               MESH_PENDING_CAPACITY) == (size_t)MESH_PENDING_CAPACITY);
    for (size_t i = 0; i < (size_t)MESH_PENDING_CAPACITY; ++i) {
        assert(expired[i].retry);
        /* Re-queue failure must keep the slot, not leak it. */
        mesh_manager_defer(&manager, expired[i].slot, MESH_ACK_TIMEOUT_MS);
        assert(manager.pending[expired[i].slot].state == MESH_SLOT_PENDING);
    }

    /* An acknowledged message never expires. */
    mesh_manager_init(&manager, 11);
    slot = mesh_manager_reserve(&manager, "1", "5", body, sizeof(body), &id);
    assert(slot >= 0);
    mesh_manager_commit(&manager, (size_t)slot);
    mesh_manager_tx_done(&manager, id, 500);
    mesh_packet_t good_ack = {.type = MESH_TYPE_ACK, .message_id = id};
    (void)strcpy(good_ack.source, "5");
    (void)strcpy(good_ack.destination, "1");
    assert(mesh_manager_ack(&manager, "1", &good_ack, NULL));
    assert(mesh_manager_expire(&manager, 1000000, expired, MESH_PENDING_CAPACITY) == (size_t)0);

    /* Capacity zero must never transition a slot. */
    mesh_manager_init(&manager, 13);
    slot = mesh_manager_reserve(&manager, "1", "2", body, sizeof(body), &id);
    assert(slot >= 0);
    mesh_manager_commit(&manager, (size_t)slot);
    mesh_manager_tx_done(&manager, id, 0);
    assert(mesh_manager_expire(&manager, 100000, expired, 0) == (size_t)0);
    assert(manager.pending[slot].state == MESH_SLOT_PENDING);

    /* Broadcasts never occupy a pending slot, so they cannot leak one. */
    assert(mesh_manager_reserve(&manager, "1", "*", body, sizeof(body), &id) < 0);

    /* v3 ACK: the sequence names the message and the peer must match. */
    mesh_manager_init(&manager, 21);
    slot = mesh_manager_reserve(&manager, "1", "9", body, sizeof(body), &id);
    assert(slot >= 0);
    manager.pending[slot].origin_seq = 1234567890123ULL;
    manager.pending[slot].message_id = (uint32_t)1234567890123ULL;
    manager.pending[slot].local_handle = 0x55;
    mesh_manager_commit(&manager, (size_t)slot);
    mesh_manager_tx_done(&manager, (uint32_t)1234567890123ULL, 0);
    local_handle = 0;
    assert(!mesh_manager_acknowledge(&manager, (uint32_t)1234567890123ULL, "8", &local_handle));
    assert(mesh_manager_acknowledge(&manager, (uint32_t)1234567890123ULL, "9", &local_handle) &&
           local_handle == 0x55);
    assert(manager.pending[slot].state == MESH_SLOT_FREE);
    assert(!mesh_manager_acknowledge(&manager, (uint32_t)1234567890123ULL, "9", NULL));
    return 0;
}


