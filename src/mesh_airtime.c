#include "mesh_airtime.h"

/* Earn `one credit per earn_ms` without losing the leftover milliseconds:
 * the bucket clock only moves by whole earn intervals. */
static void refill(mesh_airtime_bucket_t *bucket, uint32_t earn_ms,
                   uint32_t burst_ms, uint32_t now_ms)
{
    uint32_t elapsed = now_ms - bucket->last_ms;
    uint32_t earned = elapsed / earn_ms;
    if (earned == 0) return;
    bucket->last_ms += earned * earn_ms;
    bucket->credit_ms += earned;
    if (bucket->credit_ms > burst_ms) bucket->credit_ms = burst_ms;
}

void mesh_airtime_init(mesh_airtime_t *airtime, uint32_t now_ms)
{
    if (airtime == NULL) return;
    airtime->user = (mesh_airtime_bucket_t){0, now_ms};
    airtime->control = (mesh_airtime_bucket_t){0, now_ms};
}

bool mesh_airtime_allow(mesh_airtime_t *airtime, bool control, uint32_t airtime_ms,
                        uint32_t now_ms, uint32_t *wait_ms)
{
    if (airtime == NULL) return false;
    refill(&airtime->user, MESH_AIRTIME_USER_EARN_MS, MESH_AIRTIME_USER_BURST_MS, now_ms);
    refill(&airtime->control, MESH_AIRTIME_CONTROL_EARN_MS,
           MESH_AIRTIME_CONTROL_BURST_MS, now_ms);
    mesh_airtime_bucket_t *bucket = control ? &airtime->control : &airtime->user;
    uint32_t earn_ms = control ? MESH_AIRTIME_CONTROL_EARN_MS : MESH_AIRTIME_USER_EARN_MS;
    if (bucket->credit_ms >= airtime_ms)
    {
        bucket->credit_ms -= airtime_ms;
        if (wait_ms != NULL) *wait_ms = 0;
        return true;
    }
    if (wait_ms != NULL) *wait_ms = (airtime_ms - bucket->credit_ms) * earn_ms;
    return false;
}

uint32_t mesh_airtime_estimate_ms(size_t payload_length)
{
    /* Payload symbols = 8 + ceil((8*PL + 16) / 20); each symbol is 1.024 ms and
     * the 8-symbol preamble plus 4.25 symbol header takes 12.5 ms. */
    uint32_t symbols = 8u + (uint32_t)((8u * payload_length + 16u + 19u) / 20u);
    return 13u + (symbols * 1024u + 999u) / 1000u;
}

uint32_t mesh_airtime_backoff_ms(uint32_t seed)
{
    return seed % (MESH_BACKOFF_MAX_MS + 1u);
}
