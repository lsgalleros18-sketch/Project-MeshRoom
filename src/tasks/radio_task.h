#ifndef RADIO_TASK_H
#define RADIO_TASK_H

#include <stdbool.h>
#include <stdint.h>

/* Creates the radio task and waits for the radio to initialize. */
bool radio_task_start(void);

/* True when the radio initialized successfully. */
bool radio_task_ready(void);

/* /api/send asks this one budget rather than keeping a second of its own. */
uint32_t web_airtime_wait(uint32_t airtime_ms);

#endif
