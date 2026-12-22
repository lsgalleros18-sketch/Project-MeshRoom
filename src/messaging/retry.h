#ifndef RETRY_H
#define RETRY_H

#include <stdint.h>

/* Turns expired ACK deadlines into a retry or a released slot. */
void mesh_expire_pending(void);

#endif
