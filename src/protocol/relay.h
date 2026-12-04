#ifndef RELAY_H
#define RELAY_H

#include <stdbool.h>
#include <stdint.h>

#include "mesh_protocol.h"

/* Re-seals a frame under this node's prefix and queues it after delay_ms. */
bool enqueue_relay(mesh_v3_frame_t *frame, uint32_t delay_ms);

#endif
