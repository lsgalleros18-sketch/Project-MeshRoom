#ifndef MESH_NEIGHBOUR_H
#define MESH_NEIGHBOUR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Neighbour discovery from MASTERLIST.md §4 and Part 4:
 *  - HELLO every 5 min, ±10 % jitter so nodes do not beacon in step;
 *  - a neighbour is down after 3 missed HELLOs;
 *  - RSSI and SNR are kept per neighbour and smoothed for the display;
 *  - a HELLO lists the nodes its sender heard, which is how a link becomes
 *    confirmed two-way instead of one-way.
 * Nothing here talks to the radio or storage: the caller supplies time and
 * radio samples, so the whole layer is host-testable.
 */

#define MESH_HELLO_INTERVAL_MS 300000u
#define MESH_HELLO_JITTER_PERCENT 10u
#define MESH_NEIGHBOUR_LIMIT 32 /* Part 4: known nodes */
#define MESH_NEIGHBOUR_MISSED_DOWN 3
#define MESH_NEIGHBOUR_SMOOTHING 8
#define MESH_HELLO_MAX_LISTED 32
#define MESH_HELLO_MAX_PAYLOAD (1u + MESH_HELLO_MAX_LISTED * 2u)

typedef struct {
    bool used;
    bool two_way;
    uint16_t node;
    int16_t rssi_dbm; /* smoothed */
    int16_t snr_db;   /* smoothed */
    uint32_t last_heard_ms;
    uint8_t missed;
} mesh_neighbour_t;

typedef struct {
    mesh_neighbour_t entries[MESH_NEIGHBOUR_LIMIT];
} mesh_neighbour_table_t;

void mesh_neighbour_init(mesh_neighbour_table_t *table);
void mesh_neighbour_clear(mesh_neighbour_table_t *table);

/* Record any authenticated frame from node. The first sample is taken as is;
 * later ones move one eighth of the way toward the new reading. */
bool mesh_neighbour_observe(mesh_neighbour_table_t *table, uint16_t node,
                            int rssi_dbm, int snr_db, uint32_t now_ms);

/* Raise `missed` as intervals of silence pass (one interval of slack absorbs
 * the jitter) and confirm the link once the neighbour's HELLO lists us. */
void mesh_neighbour_tick(mesh_neighbour_table_t *table, uint32_t now_ms);
void mesh_neighbour_mark_two_way(mesh_neighbour_table_t *table, uint16_t node,
                                 bool two_way);

const mesh_neighbour_t *mesh_neighbour_find(const mesh_neighbour_table_t *table,
                                           uint16_t node);
size_t mesh_neighbour_live(const mesh_neighbour_table_t *table);
size_t mesh_neighbour_two_way(const mesh_neighbour_table_t *table);

/* Documented RSSI table used for the signal bars. */
uint8_t mesh_signal_bars(int rssi_dbm);

/* Interval to the next HELLO, 270-330 s from the seed. */
uint32_t mesh_hello_delay_ms(uint32_t seed);

/* HELLO payload, left open by C.1: count(1) then that many uint16 LE node
 * IDs. Returns the payload length, or 0 when it cannot be represented. */
size_t mesh_hello_encode(const uint16_t *nodes, size_t count, uint8_t *out,
                         size_t capacity);
bool mesh_hello_decode(const uint8_t *payload, size_t length, uint16_t *nodes,
                       size_t capacity, size_t *count);

#endif
