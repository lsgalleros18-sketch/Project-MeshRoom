#include "mesh_reset.h"

void mesh_reset_init(mesh_reset_t *reset)
{
    if (!reset) return;
    *reset = (mesh_reset_t){ .last_color = -1 };
}

mesh_reset_events_t mesh_reset_step(mesh_reset_t *reset, bool pressed, uint64_t now_us)
{
    mesh_reset_events_t events = {0};
    if (!reset) return events;

    uint64_t held = reset->pressed ? now_us - reset->pressed_at_us : 0;

    if (pressed && !reset->pressed) {
        /* A release and a new press restart the hold: a bounce cannot add up
         * two short holds toward a reset. */
        reset->pressed = true;
        reset->pressed_at_us = now_us;
        reset->presence_fired = false;
        reset->last_color = -1;
        held = 0;
    }

    if (pressed && reset->pressed && held >= MESH_RESET_PRESENCE_US) {
        if (!reset->presence_fired) {
            reset->presence_fired = true;
            events.presence = true;
        }
        int color = (int)(((held - MESH_RESET_PRESENCE_US) / MESH_RESET_LED_STEP_US) % 3U);
        if (color != reset->last_color) {
            reset->last_color = color;
            events.led_changed = true;
            events.led = color == 0 ? MESH_RESET_LED_RED
                       : color == 1 ? MESH_RESET_LED_AMBER
                                    : MESH_RESET_LED_GREEN;
        }
    }

    if (!pressed && reset->pressed) {
        reset->pressed = false;
        if (held >= MESH_RESET_FACTORY_US) events.factory_reset = true;
        reset->last_color = -1;
        events.led_changed = true;
        events.led = MESH_RESET_LED_OFF;
    }

    return events;
}
