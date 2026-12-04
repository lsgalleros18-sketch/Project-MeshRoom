#ifndef OUTBOX_STORE_H
#define OUTBOX_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void outbox_load(void);
void outbox_save(void);
/* Age refresh and stale reporting; saves only when an age moved. */
void outbox_maintain(void);
/* Asks one node whether the mail queued for it already arrived. */
bool outbox_query_node(uint16_t node, bool record);
void outbox_query_pending(void);
/* Mirrors the queue depth to the drawer after an entry changed. */
void outbox_note_count(void);

/* radio_task is the only caller of the queue operations below. */
bool outbox_take(uint16_t node, uint32_t now_ms, uint8_t *out, size_t capacity,
                 size_t *length, uint32_t *message_id);
bool outbox_add(uint16_t node, uint32_t message_id, const uint8_t *payload,
                size_t length, uint32_t now_ms);
bool outbox_hold(uint16_t node, uint32_t message_id, uint32_t until_ms);
bool outbox_backoff(uint16_t node, uint32_t message_id, uint32_t now_ms);
bool outbox_drop(uint16_t node, uint32_t message_id);

/* Replays the manager is still tracking for an ACK. */
void replay_track(uint32_t seq, uint16_t node, uint32_t id);
bool replay_find(uint32_t seq, unsigned *slot);
bool replay_take(unsigned slot, uint16_t *node, uint32_t *id);

#endif
