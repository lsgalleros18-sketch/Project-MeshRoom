#ifndef MESSAGE_RECEIVE_H
#define MESSAGE_RECEIVE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Allocates the duplicate cache and initializes frame acceptance. */
bool receive_init(void);

void handle_received_frame(const uint8_t *bytes, size_t length, int rssi_dbm);
/* The sender's pin just landed: the envelopes waiting on it open now. */
void receive_release_held(uint16_t node);

#endif
