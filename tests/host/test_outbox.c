#include <assert.h>
#include <string.h>

#include "mesh_outbox.h"

static void payload(uint8_t *out, size_t length, uint8_t seed)
{
    for (size_t i = 0; i < length; ++i) out[i] = (uint8_t)(seed + i);
}

int main(void)
{
    mesh_outbox_t outbox;
    mesh_outbox_init(&outbox);
    assert(mesh_outbox_count(&outbox) == 0);

    uint8_t take[MESH_V3_MAX_PAYLOAD];
    size_t take_length = 0;
    uint32_t take_id = 0;
    assert(!mesh_outbox_take(&outbox, 1234, 0, take, sizeof take, &take_length, &take_id));

    uint8_t first[8], second[8];
    payload(first, sizeof first, 1);
    payload(second, sizeof second, 2);
    assert(mesh_outbox_add_id(&outbox, 1234, 5, first, sizeof first, 0));
    assert(mesh_outbox_add_id(&outbox, 1234, 5, first, sizeof first, 0));   /* duplicate ignored */
    assert(mesh_outbox_count(&outbox) == 1);
    assert(!mesh_outbox_take(&outbox, 5678, 0, take, sizeof take, &take_length, &take_id));
    assert(mesh_outbox_take(&outbox, 1234, 0, take, sizeof take, &take_length, &take_id));
    assert(take_length == sizeof first && !memcmp(take, first, take_length) && take_id == 5);
    assert(mesh_outbox_count(&outbox) == 1);   /* take copies; it does not remove */
    assert(mesh_outbox_drop(&outbox, 1234, 5));
    assert(mesh_outbox_count(&outbox) == 0);

    /* Malformed entries are refused rather than stored. */
    assert(!mesh_outbox_add(&outbox, 0, first, sizeof first, 0));
    assert(!mesh_outbox_add(&outbox, 1234, first, 0, 0));
    assert(!mesh_outbox_add(&outbox, 1234, first, MESH_V3_MAX_PAYLOAD + 1, 0));
    assert(!mesh_outbox_add(NULL, 1234, first, sizeof first, 0));

    /* A full queue drops its oldest entry to make room for the newest. */
    uint8_t entry[8];
    for (uint8_t i = 0; i < MESH_OUTBOX_SLOTS + 1; ++i) {
        payload(entry, sizeof entry, (uint8_t)(10 + i));
        assert(mesh_outbox_add(&outbox, (uint16_t)(100 + i), entry, sizeof entry, 0));
    }
    assert(mesh_outbox_count(&outbox) == MESH_OUTBOX_SLOTS);
    assert(!mesh_outbox_take(&outbox, 100, 0, take, sizeof take, &take_length, &take_id)); /* oldest gone */
    assert(mesh_outbox_take(&outbox, 101, 0, take, sizeof take, &take_length, &take_id));
    payload(entry, sizeof entry, 11);
    assert(!memcmp(take, entry, sizeof entry));

    /* Persistence round-trips, and a damaged or truncated blob loads nothing. */
    mesh_outbox_init(&outbox);
    uint8_t blob[MESH_OUTBOX_BLOB_MAX];
    payload(first, sizeof first, 7);
    payload(second, sizeof second, 9);
    assert(mesh_outbox_add(&outbox, 1234, first, sizeof first, 0));
    assert(mesh_outbox_add(&outbox, 4321, second, sizeof second, 0));
    size_t blob_length = mesh_outbox_serialize(&outbox, blob, sizeof blob, 0);
    assert(blob_length > 3);
    mesh_outbox_t loaded;
    assert(mesh_outbox_load(&loaded, blob, blob_length, 0));
    assert(mesh_outbox_count(&loaded) == 2);
    assert(mesh_outbox_take(&loaded, 4321, 0, take, sizeof take, &take_length, &take_id));
    assert(take_length == sizeof second && !memcmp(take, second, take_length));
    assert(take_id == 0);   /* added without an id */

    assert(!mesh_outbox_load(&loaded, blob, blob_length - 1, 0));
    assert(mesh_outbox_count(&loaded) == 0);
    blob[0] = 0;
    assert(!mesh_outbox_load(&loaded, blob, blob_length, 0));
    assert(mesh_outbox_serialize(&outbox, blob, 3, 0) == 0);

    /* Message ids survive the blob and can be dropped by id (a startup mailbox
     * query names one entry without touching the rest). */
    mesh_outbox_init(&outbox);
    payload(first, sizeof first, 3);
    payload(second, sizeof second, 4);
    assert(mesh_outbox_add_id(&outbox, 1234, 77, first, sizeof first, 0));
    assert(mesh_outbox_add_id(&outbox, 1234, 88, second, sizeof second, 0));
    blob_length = mesh_outbox_serialize(&outbox, blob, sizeof blob, 0);
    assert(blob_length > 3 && mesh_outbox_load(&loaded, blob, blob_length, 0));
    mesh_outbox_entry_t snapshot[MESH_OUTBOX_SLOTS];
    assert(mesh_outbox_snapshot(&loaded, snapshot, MESH_OUTBOX_SLOTS) == 2);
    assert(snapshot[0].message_id == 77 && snapshot[1].message_id == 88);
    assert(!mesh_outbox_drop(&loaded, 1234, 99));
    assert(mesh_outbox_drop(&loaded, 1234, 77));
    assert(mesh_outbox_count(&loaded) == 1);
    assert(mesh_outbox_snapshot(&loaded, snapshot, MESH_OUTBOX_SLOTS) == 1);
    assert(snapshot[0].message_id == 88);
    assert(mesh_outbox_take(&loaded, 1234, 0, take, sizeof take, &take_length, &take_id));
    assert(take_id == 88);

    /* A failed replay waits longer each time and is dropped at the cap, so an
     * absent destination stops being retried. */
    mesh_outbox_init(&outbox);
    payload(first, sizeof first, 5);
    assert(mesh_outbox_add_id(&outbox, 777, 42, first, sizeof first, 5000));
    uint32_t now = 5000;
    for (unsigned replay = 1; replay <= MESH_OUTBOX_MAX_REPLAYS; ++replay) {
        assert(mesh_outbox_take(&outbox, 777, now, take, sizeof take, &take_length, &take_id));
        assert(mesh_outbox_count(&outbox) == 1);
        uint32_t wait = MESH_OUTBOX_BACKOFF_MS << (replay - 1);
        bool dropped = mesh_outbox_backoff(&outbox, 777, 42, now);
        assert(dropped == (replay == MESH_OUTBOX_MAX_REPLAYS));
        assert(mesh_outbox_count(&outbox) == (dropped ? 0u : 1u));
        /* Nothing is due during the wait. */
        assert(!mesh_outbox_take(&outbox, 777, now + wait - 1, take, sizeof take,
                                 &take_length, &take_id));
        now += wait;
    }

    /* An in-flight replay keeps its entry out of the replay path until the ACK
     * window closes, then the entry is due again. */
    mesh_outbox_init(&outbox);
    assert(mesh_outbox_add_id(&outbox, 808, 91, first, sizeof first, 0));
    assert(mesh_outbox_hold(&outbox, 808, 91, 30000));
    assert(!mesh_outbox_hold(&outbox, 909, 91, 30000));
    assert(!mesh_outbox_take(&outbox, 808, 29999, take, sizeof take, &take_length, &take_id));
    assert(mesh_outbox_count(&outbox) == 1);
    assert(mesh_outbox_take(&outbox, 808, 30000, take, sizeof take, &take_length, &take_id));

    /* A reboot clears the wait but keeps the spent budget. */
    mesh_outbox_init(&outbox);
    assert(mesh_outbox_add_id(&outbox, 777, 7, first, sizeof first, 0));
    assert(!mesh_outbox_backoff(&outbox, 777, 7, 0));
    blob_length = mesh_outbox_serialize(&outbox, blob, sizeof blob, 0);
    assert(blob_length > 3 && mesh_outbox_load(&loaded, blob, blob_length, 0));
    assert(mesh_outbox_take(&loaded, 777, 0, take, sizeof take, &take_length, &take_id));
    assert(!mesh_outbox_backoff(&loaded, 777, 7, 0));
    assert(!mesh_outbox_backoff(&loaded, 777, 7, 0));
    assert(mesh_outbox_backoff(&loaded, 777, 7, 0));   /* budget spent: dropped */
    assert(mesh_outbox_count(&loaded) == 0);

    /* The age adds up across a reboot: half a day queued before it and half
     * after, and the entry is reported long-failing although no single run of
     * the node was ever that long. */
    const uint32_t half = MESH_OUTBOX_STALE_MS / 2;
    mesh_outbox_init(&outbox);
    assert(mesh_outbox_add_id(&outbox, 1234, 71, first, sizeof first, 1000));
    uint32_t oldest = 0;
    assert(mesh_outbox_stale(&outbox, 1000 + half - 1, &oldest) == 0 && oldest == 0);
    blob_length = mesh_outbox_serialize(&outbox, blob, sizeof blob, 1000 + half);
    assert(blob_length > 3 && mesh_outbox_load(&loaded, blob, blob_length, 2000));   /* restart */
    assert(mesh_outbox_stale(&loaded, 2000 + half - 1, &oldest) == 0);
    assert(mesh_outbox_stale(&loaded, 2000 + half, &oldest) == 1);
    assert(oldest == MESH_OUTBOX_STALE_MS);
    /* Long past a day the age saturates instead of wrapping. */
    assert(mesh_outbox_stale(&loaded, 2000 + 40u * 24u * 3600000u, &oldest) == 1);
    assert(oldest == MESH_OUTBOX_STALE_MS);
    assert(!mesh_outbox_stale(NULL, 0, &oldest) && oldest == 0);

    /* The run is folded into the entry periodically, so a save carries the age
     * and the fold itself does not lose or double-count it. */
    mesh_outbox_init(&outbox);
    assert(mesh_outbox_add_id(&outbox, 1234, 81, first, sizeof first, 0));
    assert(!mesh_outbox_age_refresh(&outbox, MESH_OUTBOX_AGE_SAVE_MS - 1));
    assert(mesh_outbox_age_refresh(&outbox, MESH_OUTBOX_AGE_SAVE_MS));
    assert(!mesh_outbox_age_refresh(&outbox, MESH_OUTBOX_AGE_SAVE_MS + 1));
    blob_length = mesh_outbox_serialize(&outbox, blob, sizeof blob, MESH_OUTBOX_AGE_SAVE_MS);
    assert(blob_length > 3 && mesh_outbox_load(&loaded, blob, blob_length, 0));
    assert(mesh_outbox_stale(&loaded, MESH_OUTBOX_STALE_MS - MESH_OUTBOX_AGE_SAVE_MS - 1, &oldest) == 0);
    assert(mesh_outbox_stale(&loaded, MESH_OUTBOX_STALE_MS - MESH_OUTBOX_AGE_SAVE_MS, &oldest) == 1);
    assert(!mesh_outbox_age_refresh(NULL, 0));

    /* A v3 blob carries no age field and still loads, with its mail intact. */
    mesh_outbox_init(&outbox);
    payload(first, sizeof first, 21);
    assert(mesh_outbox_add_id(&outbox, 1234, 55, first, sizeof first, 0));
    blob_length = mesh_outbox_serialize(&outbox, blob, sizeof blob, 0);
    assert(blob_length == 3 + 13 + sizeof first);
    blob[1] = 3;
    memmove(blob + 3 + 9, blob + 3 + 13, sizeof first);
    blob_length -= 4;
    assert(mesh_outbox_load(&loaded, blob, blob_length, 0));
    assert(mesh_outbox_count(&loaded) == 1);
    assert(mesh_outbox_take(&loaded, 1234, 0, take, sizeof take, &take_length, &take_id));
    assert(take_id == 55 && take_length == sizeof first);
    assert(!mesh_outbox_stale(&loaded, MESH_OUTBOX_STALE_MS - 1, &oldest));

    return 0;
}
