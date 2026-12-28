#ifndef MESH_RELAY_H
#define MESH_RELAY_H

#include <stdbool.h>
#include <stdint.h>

#include "mesh_protocol.h"

/* Relay rule frozen in MASTERLIST.md C.1: origin fields never change, only the
 * forwarding fields do (remaining hops and transmitter), and a relay re-seals
 * the frame with its own nonce. */

typedef struct {
    bool deliver; /* addressed to this node, or a broadcast */
    bool forward; /* at least one hop left and not addressed here */
} mesh_relay_decision_t;

mesh_relay_decision_t mesh_relay_decide(const mesh_v3_frame_t *frame, uint16_t self);

/* One hop fewer, this node as transmitter. False when no hop remains. */
bool mesh_relay_forward(mesh_v3_frame_t *frame, uint16_t self);

/* Bounded, seeded by the frame identity so neighbours do not all repeat at once. */
uint32_t mesh_relay_delay_ms(const mesh_v3_frame_t *frame);

/* Widest random spread added to a relay delay. */
#define MESH_RELAY_JITTER_MS 120u

/* The spread a relay adds to its seeded delay, so two nodes relaying one frame
 * do not transmit at the same moment. `random` is the caller's random word,
 * which keeps this pure and host-tested. */
uint32_t mesh_relay_jitter_ms(uint32_t random);

#endif
