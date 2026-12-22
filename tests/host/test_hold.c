#include <assert.h>
#include <string.h>

#include "mesh_hold.h"

int main(void)
{
    mesh_hold_t hold;
    mesh_hold_init(&hold);

    uint8_t take[MESH_V3_MAX_PAYLOAD];
    size_t take_length = 0;
    uint32_t take_id = 0;
    assert(!mesh_hold_take(&hold, 1234, 0, take, sizeof take, &take_length, &take_id));

    uint8_t payload[4] = { 1, 2, 3, 4 };
    assert(mesh_hold_add(&hold, 1234, 77, payload, sizeof payload, 1000));
    assert(!mesh_hold_take(&hold, 5678, 1000, take, sizeof take, &take_length, &take_id));
    assert(mesh_hold_take(&hold, 1234, 1000, take, sizeof take, &take_length, &take_id));
    assert(take_length == sizeof payload && !memcmp(take, payload, take_length));
    assert(take_id == 77);

    /* Expired entries are never handed out, and a full hold makes room. */
    assert(mesh_hold_add(&hold, 11, 1, payload, sizeof payload, 0));
    assert(mesh_hold_add(&hold, 22, 2, payload, sizeof payload, 0));
    assert(mesh_hold_take(&hold, 11, MESH_HOLD_MS, take, sizeof take, &take_length, &take_id) == false);
    assert(mesh_hold_take(&hold, 22, MESH_HOLD_MS, take, sizeof take, &take_length, &take_id) == false);

    assert(mesh_hold_add(&hold, 11, 1, payload, sizeof payload, 0));
    assert(mesh_hold_add(&hold, 22, 2, payload, sizeof payload, 0));
    uint8_t third[5] = { 9, 9, 9, 9, 9 };
    assert(mesh_hold_add(&hold, 33, 3, third, sizeof third, 0));
    assert(mesh_hold_take(&hold, 11, 0, take, sizeof take, &take_length, &take_id) == false);   /* evicted */
    assert(mesh_hold_take(&hold, 22, 0, take, sizeof take, &take_length, &take_id));
    assert(mesh_hold_take(&hold, 33, 0, take, sizeof take, &take_length, &take_id));
    assert(take_length == sizeof third && !memcmp(take, third, take_length));

    /* Malformed input is refused. */
    assert(!mesh_hold_add(&hold, 0, 1, payload, sizeof payload, 0));
    assert(!mesh_hold_add(&hold, 11, 1, payload, 0, 0));
    assert(!mesh_hold_add(&hold, 11, 1, payload, MESH_V3_MAX_PAYLOAD + 1, 0));
    assert(!mesh_hold_add(NULL, 11, 1, payload, sizeof payload, 0));

    return 0;
}
