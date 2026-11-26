#ifndef MESH_AIRTIME_H
#define MESH_AIRTIME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Software airtime limiter, MASTERLIST.md §6 and Part 4:
 *  - 1 % of wall time may be spent transmitting;
 *  - 25 % of that budget is reserved for control traffic (HELLO, ACK, relay),
 *    so user messages can never starve the mesh;
 *  - a channel-busy retry waits a bounded random backoff.
 * Credits are milliseconds of earned airtime, one credit per earn interval, so
 * the arithmetic stays exact in integer time.
 */

#define MESH_AIRTIME_TOTAL_MS_PER_HOUR 36000u /* 1 % of 3 600 000 ms */
#define MESH_AIRTIME_CONTROL_SHARE_PCT 25u
#define MESH_AIRTIME_CONTROL_EARN_MS 400u /* one credit per 400 ms */
#define MESH_AIRTIME_USER_EARN_MS 134u    /* one credit per 134 ms */
#define MESH_AIRTIME_CONTROL_BURST_MS 4000u
#define MESH_AIRTIME_USER_BURST_MS 2000u
#define MESH_BACKOFF_MAX_MS 200u

typedef struct {
    uint32_t credit_ms;
    uint32_t last_ms;
} mesh_airtime_bucket_t;

typedef struct {
    mesh_airtime_bucket_t user;
    mesh_airtime_bucket_t control;
} mesh_airtime_t;

void mesh_airtime_init(mesh_airtime_t *airtime, uint32_t now_ms);

/* Spends airtime_ms from the selected budget when it fits; otherwise spends
 * nothing and writes the wait until it does. */
bool mesh_airtime_allow(mesh_airtime_t *airtime, bool control, uint32_t airtime_ms,
                        uint32_t now_ms, uint32_t *wait_ms);

/* Time on air for the fixed profile (SF7, BW125, CR4/5, 8-symbol preamble,
 * explicit header, CRC on), rounded up. A bench measurement refines this. */
uint32_t mesh_airtime_estimate_ms(size_t payload_length);

/* Bounded random backoff for a busy channel; the caller supplies the seed so
 * tests stay deterministic. */
uint32_t mesh_airtime_backoff_ms(uint32_t seed);

#endif
