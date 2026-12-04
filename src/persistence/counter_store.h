#ifndef COUNTER_STORE_H
#define COUNTER_STORE_H

#include <stdint.h>

void counter_store_init(void);
/* Reserves one 256-value block per counter in NVS. */
void counter_store_load(void);

/* Frame sequence, frame nonce and the route records' own sequence. */
uint64_t next_seq(void);
uint64_t next_nonce(void);
uint64_t next_route_seq(void);

#endif
