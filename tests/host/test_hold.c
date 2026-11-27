#include <assert.h>
#include <string.h>

#include "mesh_hold.h"

int main(void)
{
    mesh_hold_t hold;
    mesh_hold_init(&hold);

    uint8_t take[MESH_V3_MAX_PAYLOAD];
    size_t take_length = 0;
    assert(!mesh_hold_take(&hold, 1234, 0, take, sizeof take, &take_length));

    uint8_t payload[4] = { 1, 2, 3, 4 };
    assert(mesh_hold_add(&hold, 1234, payload, sizeof payload, 1000));
    assert(!mesh_hold_take(&hold, 5678, 1000, take, sizeof take, &take_length));
    assert(mesh_hold_take(&hold, 1234, 1000, take, sizeof take, &take_length));
    assert(take_length == sizeof payload && !memcmp(take, payload, take_length));

    /* Expired entries are never handed out, and a full hold makes room. */
    assert(mesh_hold_add(&hold, 11, payload, sizeof payload, 0));
    assert(mesh_hold_add(&hold, 22, payload, sizeof payload, 0));
    assert(mesh_hold_take(&hold, 11, MESH_HOLD_MS, take, sizeof take, &take_length) == false);
    assert(mesh_hold_take(&hold, 22, MESH_HOLD_MS, take, sizeof take, &take_length) == false);

    assert(mesh_hold_add(&hold, 11, payload, sizeof payload, 0));
    assert(mesh_hold_add(&hold, 22, payload, sizeof payload, 0));
    uint8_t third[5] = { 9, 9, 9, 9, 9 };
    assert(mesh_hold_add(&hold, 33, third, sizeof third, 0));
    assert(mesh_hold_take(&hold, 11, 0, take, sizeof take, &take_length) == false);   /* evicted */
    assert(mesh_hold_take(&hold, 22, 0, take, sizeof take, &take_length));
    assert(mesh_hold_take(&hold, 33, 0, take, sizeof take, &take_length));
    assert(take_length == sizeof third && !memcmp(take, third, take_length));

    /* Malformed input is refused. */
    assert(!mesh_hold_add(&hold, 0, payload, sizeof payload, 0));
    assert(!mesh_hold_add(&hold, 11, payload, 0, 0));
    assert(!mesh_hold_add(&hold, 11, payload, MESH_V3_MAX_PAYLOAD + 1, 0));
    assert(!mesh_hold_add(NULL, 11, payload, sizeof payload, 0));

    return 0;
}
