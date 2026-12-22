#ifndef MESH_AIRTIME_H
#define MESH_AIRTIME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Software airtime limiter, MASTERLIST.md §6 and Part 4:
 *  - 1 % of wall time may be spent transmitting;
 *  - 25 % of that budget is reserved for control traffic, split so that ACKs
 *    (3 000 ms/h) cannot be starved by relays and HELLOs (6 000 ms/h) and user
 *    messages (75 %) cannot starve either;
 *  - a channel-busy retry waits a bounded random backoff.
 * Credits are milliseconds of earned airtime, one credit per earn interval, so
 * the arithmetic stays exact in integer time.
 */

#define MESH_AIRTIME_TOTAL_MS_PER_HOUR 36000u /* 1 % of 3 600 000 ms */
#define MESH_AIRTIME_CONTROL_SHARE_PCT 25u
#define MESH_AIRTIME_USER_EARN_MS 134u    /* 75 %: 26 865 ms/h */
#define MESH_AIRTIME_CONTROL_EARN_MS 600u /* relays and HELLOs: 6 000 ms/h */
#define MESH_AIRTIME_ACK_EARN_MS 1200u    /* ACK reserve: 3 000 ms/h */
#define MESH_AIRTIME_CONTROL_BURST_MS 4000u
#define MESH_AIRTIME_ACK_BURST_MS 1000u
#define MESH_AIRTIME_USER_BURST_MS 2000u
#define MESH_BACKOFF_MAX_MS 200u

typedef struct {
    uint32_t credit_ms;
    uint32_t last_ms;
} mesh_airtime_bucket_t;

/* ACKs get their own bucket inside the control share: a forwarding-heavy node
 * can drain the relay budget without ever delaying an ACK. */
typedef enum {
    MESH_AIRTIME_USER,
    MESH_AIRTIME_CONTROL,
    MESH_AIRTIME_ACK,
} mesh_airtime_class_t;

typedef struct {
    mesh_airtime_bucket_t user;
    mesh_airtime_bucket_t control;
    mesh_airtime_bucket_t ack;
} mesh_airtime_t;

void mesh_airtime_init(mesh_airtime_t *airtime, uint32_t now_ms);

/* Spends airtime_ms from the selected budget when it fits; otherwise spends
 * nothing and writes the wait until it does. */
bool mesh_airtime_allow(mesh_airtime_t *airtime, mesh_airtime_class_t kind, uint32_t airtime_ms,
                        uint32_t now_ms, uint32_t *wait_ms);

/* What the class would wait before this fits; 0 when it fits now. Accrual is
 * updated, nothing is spent: the caller asks, the transmitter pays. */
uint32_t mesh_airtime_wait_ms(mesh_airtime_t *airtime, mesh_airtime_class_t kind,
                              uint32_t airtime_ms, uint32_t now_ms);

/* Time on air for the fixed profile (SF7, BW125, CR4/5, 8-symbol preamble,
 * explicit header, CRC on), rounded up. A bench measurement refines this. */
uint32_t mesh_airtime_estimate_ms(size_t payload_length);

/* Bounded random backoff for a busy channel; the caller supplies the seed so
 * tests stay deterministic. */
uint32_t mesh_airtime_backoff_ms(uint32_t seed);

#endif
