/*
 * Boot decision, separate from the ESP tasks so the startup error policy can be
 * checked on the host: a missing queue/mutex or web server aborts, a node that
 * is unconfigured or whose storage errored serves only the setup page (radio
 * stays off), and a configured node starts messaging.
 */
#ifndef MESH_BOOT_H
#define MESH_BOOT_H

#include <stdbool.h>

#include "mesh_web.h"

typedef enum {
    MESH_BOOT_ABORT = 0,
    MESH_BOOT_SETUP_ONLY,
    MESH_BOOT_RUN,
} mesh_boot_action_t;

typedef struct {
    bool resources; /* queues, mutexes and manager created */
    bool web;       /* web and identity startup succeeded */
    mesh_boot_state_t state;
} mesh_boot_inputs_t;

mesh_boot_action_t mesh_boot_plan(mesh_boot_inputs_t in);

#endif
