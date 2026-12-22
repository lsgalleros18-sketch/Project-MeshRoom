#include "persistence/outbox_store.h"

#include <stdio.h>
#include <string.h>

#include "app_state.h"
#include "esp_timer.h"
#include "mesh_web.h"
#include "messaging/message_send.h"
#include "nvs.h"

/* The serialized queue is 0.9 KB; keeping it off the 4 KB radio task stack
 * matters more than reusing the space. Only that task saves, and the load runs
 * in app_main before it starts, so one buffer is enough. */
static uint8_t s_outbox_blob[MESH_OUTBOX_BLOB_MAX];
/* radio_task owns the outbox; the counter is mirrored for the drawer. */
static mesh_outbox_t s_outbox;

/* Destinations already asked while they were in range. RAM only: after a reboot
 * every queue entry gets asked again, which is the point. A query sent at boot
 * never answers if the peer is away, so it is not recorded here. */
static uint16_t s_queried_node[MESH_OUTBOX_SLOTS];
static unsigned s_queried_count;

/* Replays the manager is still tracking for an ACK. Its ACK clears the queued
 * entry and its expiry backs the entry off. */
static struct { uint32_t seq; uint16_t node; uint32_t id; } s_replays[MESH_OUTBOX_SLOTS];

void outbox_save(void)
{
    uint8_t *blob = s_outbox_blob;
    size_t length = mesh_outbox_serialize(&s_outbox, blob, sizeof s_outbox_blob,
                                          (uint32_t)(esp_timer_get_time() / 1000));
    nvs_handle_t h = 0;
    bool ok = length && nvs_open("meshroom", NVS_READWRITE, &h) == ESP_OK;
    if (ok) {
        ok = nvs_set_blob(h, "outbox", blob, length) == ESP_OK && nvs_commit(h) == ESP_OK;
        nvs_close(h);
    }
    /* The drawer's retry count is only honest while this write succeeds. */
    mesh_web_set_queue_persist_failed(!ok);
    if (!ok) printf("[OUTBOX] Could not persist the retry queue\n");
}

void outbox_load(void)
{
    uint8_t *blob = s_outbox_blob;
    size_t length = sizeof s_outbox_blob;
    nvs_handle_t h = 0;
    mesh_outbox_init(&s_outbox);
    if (nvs_open("meshroom", NVS_READONLY, &h) != ESP_OK) return;
    if (nvs_get_blob(h, "outbox", blob, &length) == ESP_OK)
        (void)mesh_outbox_load(&s_outbox, blob, length,
                               (uint32_t)(esp_timer_get_time() / 1000));
    nvs_close(h);
    outbox_note_count();
    if (s_waiting_retry) printf("[OUTBOX] %u message(s) waiting for their node\n", s_waiting_retry);
}

void outbox_note_count(void)
{
    s_waiting_retry = mesh_outbox_count(&s_outbox);
    mesh_web_set_waiting_retry(s_waiting_retry);
}

/* Cheap enough to sample every loop: four entries and two stores. Saving only
 * when an age actually moved keeps a queue that never changes off the flash. */
void outbox_maintain(void)
{
    uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    if (mesh_outbox_age_refresh(&s_outbox, now_ms)) outbox_save();
    uint32_t oldest_ms = 0;
    unsigned stale = mesh_outbox_stale(&s_outbox, now_ms, &oldest_ms);
    mesh_web_set_outbox_stale(stale, stale ? (unsigned)(oldest_ms / 3600000u) : 0u);
}

/* Asks one node whether the mail queued for it already arrived. True when a
 * query went out now, so the caller waits for the answer instead of replaying;
 * false when the node was asked before or holds nothing we could name.
 * record is true only when the node was just heard, so the answer can come. */
bool outbox_query_node(uint16_t node, bool record)
{
    for (unsigned i = 0; i < s_queried_count; ++i)
        if (s_queried_node[i] == node) return false;
    mesh_outbox_entry_t entries[MESH_OUTBOX_SLOTS];
    size_t count = mesh_outbox_snapshot(&s_outbox, entries, MESH_OUTBOX_SLOTS);
    bool asked = false;
    for (size_t i = 0; i < count; ++i)
        if (entries[i].node == node && entries[i].message_id &&
            send_mailbox_frame(node, MESH_MAILBOX_OP_QUERY, s_self_node,
                               entries[i].message_id)) asked = true;
    if (!asked) return false;
    /* Full: forget the oldest mark, which costs one repeated query rather than
     * a node whose replay is blocked for the rest of the boot. */
    if (record) {
        if (s_queried_count == MESH_OUTBOX_SLOTS) {
            memmove(&s_queried_node[0], &s_queried_node[1],
                    sizeof s_queried_node[0] * (MESH_OUTBOX_SLOTS - 1));
            --s_queried_count;
        }
        s_queried_node[s_queried_count++] = node;
    }
    printf("[OUTBOX] Asked node %u whether its queued mail already arrived\n", (unsigned)node);
    return true;
}

/* Startup query: same question for every node holding mail of ours. A PRESENT
 * answer removes the entry, so a message that landed is never replayed. */
void outbox_query_pending(void)
{
    mesh_outbox_entry_t entries[MESH_OUTBOX_SLOTS];
    size_t count = mesh_outbox_snapshot(&s_outbox, entries, MESH_OUTBOX_SLOTS);
    for (size_t i = 0; i < count; ++i) (void)outbox_query_node(entries[i].node, false);
}

bool outbox_take(uint16_t node, uint32_t now_ms, uint8_t *out, size_t capacity,
                 size_t *length, uint32_t *message_id)
{
    return mesh_outbox_take(&s_outbox, node, now_ms, out, capacity, length, message_id);
}

bool outbox_add(uint16_t node, uint32_t message_id, const uint8_t *payload,
                size_t length, uint32_t now_ms)
{
    return mesh_outbox_add_id(&s_outbox, node, message_id, payload, length, now_ms);
}

bool outbox_hold(uint16_t node, uint32_t message_id, uint32_t until_ms)
{
    return mesh_outbox_hold(&s_outbox, node, message_id, until_ms);
}

bool outbox_backoff(uint16_t node, uint32_t message_id, uint32_t now_ms)
{
    return mesh_outbox_backoff(&s_outbox, node, message_id, now_ms);
}

bool outbox_drop(uint16_t node, uint32_t message_id)
{
    return mesh_outbox_drop(&s_outbox, node, message_id);
}

void replay_track(uint32_t seq, uint16_t node, uint32_t id)
{
    for (unsigned i = 0; i < MESH_OUTBOX_SLOTS; ++i) {
        if (s_replays[i].seq) continue;
        s_replays[i].seq = seq;
        s_replays[i].node = node;
        s_replays[i].id = id;
        return;
    }
    /* One live replay per queued entry, so this only happens if the outbox was
     * rewritten underneath us; the oldest pairing is the safest to forget. */
    s_replays[0].seq = seq;
    s_replays[0].node = node;
    s_replays[0].id = id;
}

bool replay_find(uint32_t seq, unsigned *out)
{
    for (unsigned i = 0; i < MESH_OUTBOX_SLOTS; ++i)
        if (s_replays[i].seq && s_replays[i].seq == seq) { *out = i; return true; }
    return false;
}

bool replay_take(unsigned slot, uint16_t *node, uint32_t *id)
{
    if (slot >= MESH_OUTBOX_SLOTS || !s_replays[slot].seq) return false;
    if (node) *node = s_replays[slot].node;
    if (id) *id = s_replays[slot].id;
    s_replays[slot].seq = 0;
    return true;
}
