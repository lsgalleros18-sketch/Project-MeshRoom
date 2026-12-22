/*
 * BOOT-hold state machine, kept free of GPIO and LED code so a host test can
 * drive it with a simulated button and clock.
 *
 * A hold past 3 s proves someone is at the node and opens the first-admin claim
 * once; releasing past 5 s starts a factory reset. The LED colour cycles only
 * while the hold is past 3 s, and the reset is decided on release, exactly as
 * the task loop did before this module existed.
 */
#ifndef MESH_RESET_H
#define MESH_RESET_H

#include <stdbool.h>
#include <stdint.h>

#define MESH_RESET_PRESENCE_US 3000000ULL
#define MESH_RESET_FACTORY_US 5000000ULL
#define MESH_RESET_LED_STEP_US 350000ULL

typedef enum {
    MESH_RESET_LED_OFF = 0,
    MESH_RESET_LED_RED,
    MESH_RESET_LED_AMBER,
    MESH_RESET_LED_GREEN,
} mesh_reset_led_t;

typedef struct {
    bool pressed;
    bool presence_fired;
    uint64_t pressed_at_us;
    int last_color; /* -1 before the first colour of a hold */
} mesh_reset_t;

typedef struct {
    bool presence;      /* 3 s threshold crossed on this step */
    bool factory_reset; /* released at or after 5 s */
    bool led_changed;
    mesh_reset_led_t led;
} mesh_reset_events_t;

void mesh_reset_init(mesh_reset_t *reset);
/* One poll step; `pressed` is the active-low BOOT level. */
mesh_reset_events_t mesh_reset_step(mesh_reset_t *reset, bool pressed, uint64_t now_us);

#endif
