#include "mock_radio.h"

#include <string.h>

#include "mesh_protocol.h"

typedef struct {
    uint8_t bytes[MESH_RADIO_PACKET_LIMIT];
    uint8_t length;
    uint64_t due_ms;
    bool used;
} mock_frame_t;

typedef struct {
    mock_frame_t inbox[MOCK_BUS_QUEUE];
} mock_node_t;

static mock_node_t s_nodes[MOCK_BUS_NODES];
static bool s_link[MOCK_BUS_NODES][MOCK_BUS_NODES];
static unsigned s_selected;
static unsigned s_nodes_joined;
static unsigned s_loss_percent;
static unsigned s_duplicate_percent;
static uint32_t s_latency_ms;
static uint64_t s_clock_ms;
static uint32_t s_seed = 12345;
static unsigned s_transmissions;

static uint32_t next_random(void)
{
    s_seed = s_seed * 1103515245u + 12345u;
    return (s_seed >> 16) & 0x7FFFu;
}

static bool enqueue(unsigned node, const uint8_t *bytes, size_t length, uint64_t due)
{
    for (unsigned i = 0; i < MOCK_BUS_QUEUE; ++i) {
        mock_frame_t *slot = &s_nodes[node].inbox[i];
        if (slot->used) continue;
        memcpy(slot->bytes, bytes, length);
        slot->length = (uint8_t)length;
        slot->due_ms = due;
        slot->used = true;
        return true;
    }
    return false;
}

void mock_bus_reset(void)
{
    memset(s_nodes, 0, sizeof s_nodes);
    for (unsigned a = 0; a < MOCK_BUS_NODES; ++a)
        for (unsigned b = 0; b < MOCK_BUS_NODES; ++b) s_link[a][b] = a != b;
    s_selected = 0;
    s_nodes_joined = MOCK_BUS_NODES;
    s_loss_percent = 0;
    s_duplicate_percent = 0;
    s_latency_ms = 5;
    s_clock_ms = 0;
    s_seed = 12345;
    s_transmissions = 0;
}

void mock_bus_configure(unsigned loss_percent, unsigned duplicate_percent,
                        uint32_t latency_ms)
{
    s_loss_percent = loss_percent > 100 ? 100 : loss_percent;
    s_duplicate_percent = duplicate_percent > 100 ? 100 : duplicate_percent;
    s_latency_ms = latency_ms;
}

void mock_bus_advance(uint32_t ms) { s_clock_ms += ms; }

void mock_bus_select(unsigned node) { s_selected = node < MOCK_BUS_NODES ? node : 0; }

void mock_bus_link_all(bool connected)
{
    for (unsigned a = 0; a < MOCK_BUS_NODES; ++a)
        for (unsigned b = 0; b < MOCK_BUS_NODES; ++b) s_link[a][b] = a != b && connected;
}

void mock_bus_set_link(unsigned from, unsigned to, bool connected)
{
    if (from >= MOCK_BUS_NODES || to >= MOCK_BUS_NODES || from == to) return;
    s_link[from][to] = connected;
}

unsigned mock_bus_transmissions(void) { return s_transmissions; }

static esp_err_t mock_init(void) { return ESP_OK; }

static bool mock_send(const uint8_t *payload, size_t length)
{
    if (!payload || length == 0 || length > MESH_RADIO_PACKET_LIMIT) return false;
    ++s_transmissions;
    bool delivered = false;
    for (unsigned node = 0; node < s_nodes_joined; ++node) {
        if (node == s_selected || !s_link[s_selected][node]) continue;
        if ((unsigned)(next_random() % 100u) < s_loss_percent) continue;
        uint64_t due = s_clock_ms + s_latency_ms;
        delivered |= enqueue(node, payload, length, due);
        if ((unsigned)(next_random() % 100u) < s_duplicate_percent)
            delivered |= enqueue(node, payload, length, due + 1);
    }
    /* A radio that reached nobody reported no delivery; the firmware ignores
     * this, but the simulation uses it to detect a fully isolated node. */
    return delivered;
}

static bool mock_poll(uint8_t *payload, size_t capacity, size_t *length, int *rssi_dbm)
{
    if (!payload || !length) return false;
    for (unsigned i = 0; i < MOCK_BUS_QUEUE; ++i) {
        mock_frame_t *slot = &s_nodes[s_selected].inbox[i];
        if (!slot->used || slot->due_ms > s_clock_ms) continue;
        if (slot->length > capacity) { slot->used = false; return false; }
        memcpy(payload, slot->bytes, slot->length);
        *length = slot->length;
        if (rssi_dbm) *rssi_dbm = -80 - (int)(s_selected * 3);
        slot->used = false;
        return true;
    }
    return false;
}

static uint8_t mock_version(void) { return 0x12; }

static const mesh_radio_t s_mock_radio = { "mock", mock_init, mock_send, mock_poll, mock_version };

const mesh_radio_t *mock_bus_radio(void) { return &s_mock_radio; }
