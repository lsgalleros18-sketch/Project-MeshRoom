#ifndef RELAY_H
#define RELAY_H

#include <stdbool.h>
#include <stdint.h>

#include "mesh_protocol.h"

/* Re-seals a frame under this node's prefix and queues it after delay_ms.
 * Random jitter is added on top, so two relays of one frame do not collide. */
bool enqueue_relay(mesh_v3_frame_t *frame, uint32_t delay_ms);

/* The same original frame arrived again, so another node carried it: drop our
 * queued copy of it. */
void relay_cancel(uint16_t origin_node, uint32_t origin_seq);

#endif
