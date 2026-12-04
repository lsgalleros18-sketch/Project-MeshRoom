#ifndef MAILBOX_STORE_H
#define MAILBOX_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Creates the mailbox lock; call before any task can reach the mailbox. */
void mailbox_store_init(void);
void mailbox_load(void);
void mailbox_save(void);
/* Drops mail past its lifetime and persists the result. */
void mailbox_maintain(void);
void mailbox_flush(void);

/* Keeps a received copy for this node's accounts; notifies the drawer. */
bool mailbox_store_add(uint16_t origin, const char *account, uint32_t message_id,
                       const uint8_t *payload, size_t length);
bool mailbox_has(uint16_t sender_node, uint32_t message_id);

/* Read state for the web task; `mark` is the recipient's explicit read. */
int mailbox_receipt(uint16_t sender_node, uint32_t message_id,
                    const char *viewer, bool admin, bool mark);
void mailbox_resend_pending_receipt(uint16_t node);

#endif
