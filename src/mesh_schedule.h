/*
 * Transmission class order for the shared radio:
 *   1. ACKs, up to MESH_SCHED_ACK_BURST in a row, so chat cannot delay a
 *      delivery confirmation;
 *   2. essential control (HELLO beacons and route records);
 *   3. chat;
 *   4. background (relayed frames).
 * A background frame that stayed ready through MESH_SCHED_BACKGROUND_AGE
 * selections is promoted ahead of control and chat, so a busy queue cannot
 * starve relaying. ACKs keep their place ahead of that rescue, and the burst
 * cap keeps an ACK stream from starving the rest.
 *
 * The scheduler only chooses: readiness (queue non-empty, relay due, airtime
 * fit) is decided by the caller, so this stays pure and host-testable.
 */
#ifndef MESH_SCHEDULE_H
#define MESH_SCHEDULE_H

#include <stdbool.h>

#define MESH_SCHED_ACK_BURST 3
#define MESH_SCHED_BACKGROUND_AGE 8

typedef enum {
    MESH_SCHED_NONE = 0,
    MESH_SCHED_ACK,
    MESH_SCHED_CONTROL,
    MESH_SCHED_CHAT,
    MESH_SCHED_BACKGROUND,
} mesh_sched_class_t;

typedef struct {
    bool ack_ready;
    bool control_ready;
    bool chat_ready;
    bool background_ready;
    unsigned completed_acks; /* consecutive ACKs already sent */
    unsigned background_age; /* passes background was ready but not chosen */
} mesh_sched_input_t;

typedef struct {
    mesh_sched_class_t chosen;
    unsigned background_age; /* value to carry into the next pass */
} mesh_sched_result_t;

mesh_sched_result_t mesh_sched_next(const mesh_sched_input_t *input);

#endif
