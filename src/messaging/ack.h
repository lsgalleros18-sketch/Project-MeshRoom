#ifndef ACK_H
#define ACK_H

#include <stdbool.h>
#include <stdint.h>

#include "mesh_protocol.h"

bool queue_ack(uint16_t origin_node, uint64_t origin_seq);
void handle_ack_frame(const mesh_v3_frame_t *frame);
void mesh_on_tx_done(uint32_t id);
void mesh_on_tx_failed(uint32_t id);

#endif
