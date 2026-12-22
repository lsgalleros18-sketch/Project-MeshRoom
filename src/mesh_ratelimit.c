#include "mesh_ratelimit.h"

static uint32_t refill(mesh_rl_entry_t *e, uint32_t key, uint32_t now_ms, uint32_t cap_ms)
{
    if (!e->used || e->key != key) {
        e->used = true; e->key = key; e->credit_ms = cap_ms; e->last_ms = now_ms;
        return cap_ms;
    }
    uint32_t earned = now_ms - e->last_ms; /* unsigned subtraction survives clock wrap */
    e->last_ms = now_ms;
    e->credit_ms = earned >= cap_ms - e->credit_ms ? cap_ms : e->credit_ms + earned;
    return e->credit_ms;
}

bool mesh_rl_allow(mesh_rl_t *rl, uint32_t station, uint32_t now_ms, uint32_t *retry_after_ms)
{
    mesh_rl_entry_t *e = &rl->stations[station % MESH_RL_STATIONS];
    uint32_t station_credit = refill(e, station, now_ms, MESH_RL_STATION_CAP_MS);
    uint32_t node_credit = refill(&rl->node, 0, now_ms, MESH_RL_NODE_CAP_MS);
    if (station_credit >= MESH_RL_COST_MS && node_credit >= MESH_RL_COST_MS) {
        e->credit_ms -= MESH_RL_COST_MS;
        rl->node.credit_ms -= MESH_RL_COST_MS;
        return true;
    }
    if (retry_after_ms) {
        uint32_t station_wait = station_credit >= MESH_RL_COST_MS ? 0 : MESH_RL_COST_MS - station_credit;
        uint32_t node_wait = node_credit >= MESH_RL_COST_MS ? 0 : MESH_RL_COST_MS - node_credit;
        *retry_after_ms = station_wait > node_wait ? station_wait : node_wait;
    }
    return false;
}
