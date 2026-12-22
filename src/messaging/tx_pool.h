#ifndef TX_POOL_H
#define TX_POOL_H

#include <stdbool.h>
#include <stdint.h>

#include "mesh_protocol.h"

/* Frames waiting for the radio live here, not in the queues: a queue operation
 * then copies one byte instead of a whole frame. 32 covers the 24 DATA slots
 * plus 8 ACKs; a HELLO or relay frame that finds no slot is reported exactly
 * like a full queue, which every caller already handles. */
#define TX_POOL_SLOTS 32

typedef uint8_t tx_handle_t;

typedef struct {
    uint8_t bytes[MESH_V3_MAX_FRAME];
    uint16_t length;
    uint32_t message_id;
    uint32_t local_handle;
    uint8_t type;
    bool awaiting_ack;
    uint64_t due_ms; /* relay only: earliest time this frame may go out */
} tx_frame_t;

void tx_pool_init(void);

/* Who holds the handle owns the frame: the producer until the queue send
 * succeeds, radio_task after it dequeues. NULL means every slot is in flight. */
tx_frame_t *tx_pool_alloc(tx_handle_t *handle);
tx_frame_t *tx_pool_get(tx_handle_t handle);
void tx_pool_free(tx_handle_t handle);

#endif
