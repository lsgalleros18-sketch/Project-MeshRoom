#ifndef COUNTER_STORE_H
#define COUNTER_STORE_H

#include <stdint.h>

#include "esp_err.h"

void counter_store_init(void);
/* Reserves one 256-value block per counter in NVS and returns this boot's
 * random nonce prefix. Returns an error when any read, write or commit fails;
 * the caller must then keep the radio off. */
esp_err_t counter_store_load(uint32_t *nonce_prefix_out);

/* Frame sequence, frame nonce and the route records' own sequence. They return
 * 0 when no value can be reserved; callers must send nothing on 0. */
uint64_t next_seq(void);
uint64_t next_nonce(void);
uint64_t next_route_seq(void);

#endif
