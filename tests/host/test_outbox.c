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
    assert(!mesh_outbox_pop(&outbox, 1234, take, sizeof take, &take_length));

    uint8_t first[8], second[8];
    payload(first, sizeof first, 1);
    payload(second, sizeof second, 2);
    assert(mesh_outbox_add(&outbox, 1234, first, sizeof first));
    assert(mesh_outbox_add(&outbox, 1234, first, sizeof first));   /* duplicate ignored */
    assert(mesh_outbox_count(&outbox) == 1);
    assert(mesh_outbox_pop(&outbox, 5678, take, sizeof take, &take_length) == false);
    assert(mesh_outbox_pop(&outbox, 1234, take, sizeof take, &take_length));
    assert(take_length == sizeof first && !memcmp(take, first, take_length));
    assert(mesh_outbox_count(&outbox) == 0);

    /* Malformed entries are refused rather than stored. */
    assert(!mesh_outbox_add(&outbox, 0, first, sizeof first));
    assert(!mesh_outbox_add(&outbox, 1234, first, 0));
    assert(!mesh_outbox_add(&outbox, 1234, first, MESH_V3_MAX_PAYLOAD + 1));
    assert(!mesh_outbox_add(NULL, 1234, first, sizeof first));

    /* A full queue drops its oldest entry to make room for the newest. */
    uint8_t entry[8];
    for (uint8_t i = 0; i < MESH_OUTBOX_SLOTS + 1; ++i) {
        payload(entry, sizeof entry, (uint8_t)(10 + i));
        assert(mesh_outbox_add(&outbox, (uint16_t)(100 + i), entry, sizeof entry));
    }
    assert(mesh_outbox_count(&outbox) == MESH_OUTBOX_SLOTS);
    assert(!mesh_outbox_pop(&outbox, 100, take, sizeof take, &take_length));   /* oldest gone */
    assert(mesh_outbox_pop(&outbox, 101, take, sizeof take, &take_length));
    payload(entry, sizeof entry, 11);
    assert(!memcmp(take, entry, sizeof entry));

    /* Persistence round-trips, and a damaged or truncated blob loads nothing. */
    mesh_outbox_init(&outbox);
    uint8_t blob[MESH_OUTBOX_BLOB_MAX];
    payload(first, sizeof first, 7);
    payload(second, sizeof second, 9);
    assert(mesh_outbox_add(&outbox, 1234, first, sizeof first));
    assert(mesh_outbox_add(&outbox, 4321, second, sizeof second));
    size_t blob_length = mesh_outbox_serialize(&outbox, blob, sizeof blob);
    assert(blob_length > 3);
    mesh_outbox_t loaded;
    assert(mesh_outbox_load(&loaded, blob, blob_length));
    assert(mesh_outbox_count(&loaded) == 2);
    assert(mesh_outbox_pop(&loaded, 4321, take, sizeof take, &take_length));
    assert(take_length == sizeof second && !memcmp(take, second, take_length));

    assert(!mesh_outbox_load(&loaded, blob, blob_length - 1));
    assert(mesh_outbox_count(&loaded) == 0);
    blob[0] = 0;
    assert(!mesh_outbox_load(&loaded, blob, blob_length));
    assert(mesh_outbox_serialize(&outbox, blob, 3) == 0);

    return 0;
}
