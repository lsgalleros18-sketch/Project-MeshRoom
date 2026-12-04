#include <assert.h>
#include <stdio.h>

#include "mesh_boot.h"
#include "mesh_reset.h"

static mesh_reset_events_t at(mesh_reset_t *reset, bool pressed, uint64_t us)
{
    return mesh_reset_step(reset, pressed, us);
}

int main(void)
{
    /* Startup policy: a missing queue/mutex or web server is fatal; setup and a
     * storage error both keep the radio off; only a configured node runs. */
    assert(mesh_boot_plan((mesh_boot_inputs_t){ false, true, MESH_BOOT_CONFIGURED }) == MESH_BOOT_ABORT);
    assert(mesh_boot_plan((mesh_boot_inputs_t){ true, false, MESH_BOOT_CONFIGURED }) == MESH_BOOT_ABORT);
    assert(mesh_boot_plan((mesh_boot_inputs_t){ false, false, MESH_BOOT_UNCONFIGURED }) == MESH_BOOT_ABORT);
    assert(mesh_boot_plan((mesh_boot_inputs_t){ true, true, MESH_BOOT_UNCONFIGURED }) == MESH_BOOT_SETUP_ONLY);
    assert(mesh_boot_plan((mesh_boot_inputs_t){ true, true, MESH_BOOT_STORAGE_ERROR }) == MESH_BOOT_SETUP_ONLY);
    assert(mesh_boot_plan((mesh_boot_inputs_t){ true, true, MESH_BOOT_CONFIGURED }) == MESH_BOOT_RUN);

    mesh_reset_t reset;
    mesh_reset_events_t event;

    /* Idle: nothing to report. */
    mesh_reset_init(&reset);
    event = at(&reset, false, 0);
    assert(!event.presence && !event.factory_reset && !event.led_changed);

    /* A short tap before 3 s proves nothing and never resets; the LED goes off
     * on release even though it was never lit. */
    at(&reset, true, 1000);
    event = at(&reset, true, 1000 + MESH_RESET_PRESENCE_US - 1);
    assert(!event.presence && !event.led_changed);
    event = at(&reset, false, 1000 + MESH_RESET_PRESENCE_US - 1);
    assert(!event.presence && !event.factory_reset);
    assert(event.led_changed && event.led == MESH_RESET_LED_OFF);

    /* Exactly 3 s opens presence once and starts the red/amber/green cycle. */
    mesh_reset_init(&reset);
    at(&reset, true, 0);
    event = at(&reset, true, MESH_RESET_PRESENCE_US);
    assert(event.presence && event.led_changed && event.led == MESH_RESET_LED_RED);
    event = at(&reset, true, MESH_RESET_PRESENCE_US + MESH_RESET_LED_STEP_US - 1);
    assert(!event.presence && !event.led_changed);
    event = at(&reset, true, MESH_RESET_PRESENCE_US + MESH_RESET_LED_STEP_US);
    assert(event.led_changed && event.led == MESH_RESET_LED_AMBER);
    event = at(&reset, true, MESH_RESET_PRESENCE_US + 2 * MESH_RESET_LED_STEP_US);
    assert(event.led == MESH_RESET_LED_GREEN);
    event = at(&reset, true, MESH_RESET_PRESENCE_US + 3 * MESH_RESET_LED_STEP_US);
    assert(event.led == MESH_RESET_LED_RED);

    /* Holding past 5 s does not reset while still held: presence fires at 3 s,
     * the reset is decided on release. */
    mesh_reset_init(&reset);
    at(&reset, true, 0);
    event = at(&reset, true, 6 * 1000000ULL);
    assert(event.presence && !event.factory_reset);
    event = at(&reset, true, 7 * 1000000ULL);
    assert(!event.presence && !event.factory_reset);
    event = at(&reset, false, 7 * 1000000ULL);
    assert(event.factory_reset && event.led_changed && event.led == MESH_RESET_LED_OFF);

    /* Boundaries: release at exactly 5 s resets, 5 s minus 1 us does not. */
    mesh_reset_init(&reset);
    at(&reset, true, 0);
    event = at(&reset, false, MESH_RESET_FACTORY_US);
    assert(event.factory_reset);
    mesh_reset_init(&reset);
    at(&reset, true, 0);
    event = at(&reset, false, MESH_RESET_FACTORY_US - 1);
    assert(!event.factory_reset && event.led == MESH_RESET_LED_OFF);

    /* A bounce restarts the hold, so 4 s + release + 4 s is not a reset and
     * the second hold gets its own presence only after 3 s. */
    mesh_reset_init(&reset);
    at(&reset, true, 0);
    at(&reset, true, 4 * 1000000ULL);
    event = at(&reset, false, 4 * 1000000ULL);
    assert(!event.factory_reset);
    event = at(&reset, true, 4100000ULL);
    assert(!event.presence && !event.led_changed);
    event = at(&reset, false, 4100000ULL + MESH_RESET_FACTORY_US - 1);
    assert(!event.factory_reset && event.led == MESH_RESET_LED_OFF);

    /* Release after 3 s but before 5 s keeps the presence side effect only. */
    mesh_reset_init(&reset);
    at(&reset, true, 0);
    assert(at(&reset, true, 3 * 1000000ULL).presence);
    event = at(&reset, false, 4 * 1000000ULL);
    assert(!event.factory_reset);

    puts("boot/reset: all checks passed");
    return 0;
}
