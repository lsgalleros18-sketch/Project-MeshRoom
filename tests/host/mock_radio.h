#ifndef MOCK_RADIO_H
#define MOCK_RADIO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mesh_radio.h"

/* In-memory radio bus for host simulation: every send reaches every other node
 * after a fixed latency, subject to loss and duplication knobs. */

#define MOCK_BUS_NODES 8
#define MOCK_BUS_QUEUE 64

void mock_bus_reset(void);
void mock_bus_configure(unsigned loss_percent, unsigned duplicate_percent,
                        uint32_t latency_ms);
void mock_bus_advance(uint32_t ms);
void mock_bus_select(unsigned node);
/* Topology: every pair is connected after reset; cut links to model a line. */
void mock_bus_link_all(bool connected);
void mock_bus_set_link(unsigned from, unsigned to, bool connected);
const mesh_radio_t *mock_bus_radio(void);
unsigned mock_bus_transmissions(void);

#endif
