#ifndef PROTOCOL_HANDLERS_H
#define PROTOCOL_HANDLERS_H

#include <stdbool.h>

#include "mesh_protocol.h"

void handle_identity_frame(const mesh_v3_frame_t *frame);
void handle_hello_frame(const mesh_v3_frame_t *frame);
void handle_mailbox_frame(const mesh_v3_frame_t *frame);
void handle_route_frame(const mesh_v3_frame_t *frame);
void handle_route_request_frame(const mesh_v3_frame_t *frame);

bool queue_identity(const char *user);
void announce_identity(void);
void queue_hello(void);
void queue_route_record(void);
void queue_route_request(void);

#endif
