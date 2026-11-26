#ifndef MESH_RATELIMIT_H
#define MESH_RATELIMIT_H
#include <stdbool.h>
#include <stdint.h>

/* PART 5 §6: one post per 5 s per station and 12 per minute node-wide, burst 2
 * and 3. Credits are milliseconds of earned allowance, not airtime. */
#define MESH_RL_COST_MS 5000u
#define MESH_RL_STATION_CAP_MS 10000u /* burst 2 */
#define MESH_RL_NODE_CAP_MS 15000u    /* burst 3 */
#define MESH_RL_STATIONS 4u           /* MAX_CLIENTS */

typedef struct {
    bool used;
    uint32_t key;
    uint32_t credit_ms;
    uint32_t last_ms;
} mesh_rl_entry_t;

typedef struct {
    mesh_rl_entry_t stations[MESH_RL_STATIONS];
    mesh_rl_entry_t node;
} mesh_rl_t;

/* Takes one post if both limits allow it, otherwise leaves both untouched and
 * writes the wait until they do. A station whose address hashes to an occupied
 * slot evicts it, so rotating addresses still hits the node-wide bucket. */
bool mesh_rl_allow(mesh_rl_t *rl, uint32_t station, uint32_t now_ms, uint32_t *retry_after_ms);
#endif
