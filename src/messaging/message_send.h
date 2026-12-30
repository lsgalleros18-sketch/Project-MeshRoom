#ifndef MESSAGE_SEND_H
#define MESSAGE_SEND_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mesh_protocol.h"
#include "mesh_web.h"

bool mesh_send(const char *destination, const char *to, const char *sender_name,
               const char *sender_account, const uint8_t *payload, size_t length,
               uint32_t local_handle, uint32_t *sent_id, mesh_web_send_error_t *error);

/* One mailbox control frame: a query to a destination, or its answer back. */
bool send_mailbox_frame(uint16_t to_node, uint8_t op, uint16_t sender_node,
                        uint32_t message_id);
/* Seals a sealed-by-construction control frame and queues it. */
bool send_control_frame(mesh_v3_frame_t *frame);

/* Resends a queued payload verbatim, so a sealed DM stays sealed. */
bool transmit_stored(const char *destination, const uint8_t *payload,
                     size_t payload_length, uint32_t *sent_seq);

typedef enum { DM_NOT_SEALED, DM_OPENED, DM_UNOPENABLE } dm_open_result_t;

/* UNOPENABLE is separate from NOT_SEALED so the caller can hold an envelope
 * whose sender's key has not arrived yet. */
dm_open_result_t dm_open_sealed(uint16_t origin_node, const uint8_t *payload,
                                size_t payload_length, mesh_data_view_t *message,
                                uint8_t *plaintext, size_t capacity,
                                const char *to_account, uint8_t flags);

#endif
