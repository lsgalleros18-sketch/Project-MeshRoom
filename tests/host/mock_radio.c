#include "mock_radio.h"

#include <string.h>

#include "mesh_protocol.h"

typedef struct {
    uint8_t bytes[MESH_RADIO_PACKET_LIMIT];
    uint8_t length;
    uint8_t from;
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
static unsigned s_collision_percent;
static unsigned s_reorder_percent;
static uint32_t s_latency_ms;
static uint64_t s_clock_ms;
static uint32_t s_seed = 12345;
static unsigned s_transmissions;
static bool s_half_duplex;
static bool s_hidden_terminals;
static uint32_t s_busy_until[MOCK_BUS_NODES];

/* shortcut: one frame occupies the radio for a coarse length-based window, not
 * the real airtime; upgrade if half-duplex timing ever needs to be exact. */
static uint32_t busy_ms(size_t length) { return 20u + (uint32_t)length; }

static uint32_t next_random(void)
{
    s_seed = s_seed * 1103515245u + 12345u;
    return (s_seed >> 16) & 0x7FFFu;
}

static bool enqueue(unsigned node, unsigned from, const uint8_t *bytes, size_t length, uint64_t due)
{
    for (unsigned i = 0; i < MOCK_BUS_QUEUE; ++i) {
        mock_frame_t *slot = &s_nodes[node].inbox[i];
        if (slot->used) continue;
        memcpy(slot->bytes, bytes, length);
        slot->length = (uint8_t)length;
        slot->from = (uint8_t)from;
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
    s_collision_percent = 0;
    s_reorder_percent = 0;
    s_latency_ms = 5;
    s_clock_ms = 0;
    s_seed = 12345;
    s_transmissions = 0;
    s_half_duplex = false;
    s_hidden_terminals = false;
    memset(s_busy_until, 0, sizeof s_busy_until);
}

void mock_bus_configure(unsigned loss_percent, unsigned duplicate_percent,
                        uint32_t latency_ms)
{
    s_loss_percent = loss_percent > 100 ? 100 : loss_percent;
    s_duplicate_percent = duplicate_percent > 100 ? 100 : duplicate_percent;
    s_latency_ms = latency_ms;
}

/* C.2 extension: a half-duplex node cannot hear while it transmits, so a frame
 * that arrives inside its own busy window is lost. */
void mock_bus_configure_half_duplex(bool enabled) { s_half_duplex = enabled; }

/* C.2 extension: two nodes that cannot hear each other transmit at once; the
 * receiver hears both and loses both. */
void mock_bus_configure_hidden_terminals(bool enabled) { s_hidden_terminals = enabled; }

void mock_bus_advance(uint32_t ms)
{
    s_clock_ms += ms;
    if (!s_half_duplex && !s_hidden_terminals) return;
    for (unsigned node = 0; node < s_nodes_joined; ++node) {
        mock_frame_t *inbox = s_nodes[node].inbox;
        if (s_half_duplex)
            for (unsigned i = 0; i < MOCK_BUS_QUEUE; ++i)
                if (inbox[i].used && inbox[i].due_ms <= s_clock_ms &&
                    inbox[i].from != node && s_busy_until[node] > inbox[i].due_ms)
                    inbox[i].used = false;
        if (s_hidden_terminals)
            for (unsigned i = 0; i < MOCK_BUS_QUEUE; ++i) {
                if (!inbox[i].used || inbox[i].due_ms > s_clock_ms) continue;
                for (unsigned j = i + 1; j < MOCK_BUS_QUEUE; ++j)
                    if (inbox[j].used && inbox[j].due_ms == inbox[i].due_ms &&
                        inbox[j].from != inbox[i].from) {
                        inbox[i].used = false;
                        inbox[j].used = false;
                        break;
                    }
            }
    }
}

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
    s_busy_until[s_selected] = s_clock_ms + busy_ms(length);
    bool delivered = false;
    for (unsigned node = 0; node < s_nodes_joined; ++node) {
        if (node == s_selected || !s_link[s_selected][node]) continue;
        if ((unsigned)(next_random() % 100u) < s_loss_percent) continue;
        if ((unsigned)(next_random() % 100u) < s_collision_percent) {
            /* collision: drop this frame; another may succeed */
            continue;
        }
        uint64_t due = s_clock_ms + s_latency_ms;
        delivered |= enqueue(node, s_selected, payload, length, due);
        if ((unsigned)(next_random() % 100u) < s_duplicate_percent)
            delivered |= enqueue(node, s_selected, payload, length, due + 1);
    }
    /* A radio that reached nobody reported no delivery; the firmware ignores
     * this, but the simulation uses it to detect a fully isolated node. */
    return delivered;
}

/* C.2: collision simulation — sometimes two nodes transmit on the same slot;
     * the receiver drops the frame with probability s_collision_percent. */
void mock_bus_configure_collision(unsigned pct)
{
    s_collision_percent = pct > 100 ? 100 : pct;
}

/* C.3: reorder simulation — occasionally skip a frame so the next is seen first. */
void mock_bus_configure_reorder(unsigned pct)
{
    s_reorder_percent = pct > 100 ? 100 : pct;
}

static bool mock_poll(uint8_t *payload, size_t capacity, size_t *length, int *rssi_dbm)
{
    if (!payload || !length) return false;
    mock_frame_t *inbox = s_nodes[s_selected].inbox;
    unsigned pick = MOCK_BUS_QUEUE;
    for (unsigned i = 0; i < MOCK_BUS_QUEUE; ++i)
        if (inbox[i].used && inbox[i].due_ms <= s_clock_ms) { pick = i; break; }
    if (pick == MOCK_BUS_QUEUE) return false;
    /* C.3: reorder — sometimes deliver a later ready frame, never stall. */
    if (s_reorder_percent && (next_random() % 100u) < s_reorder_percent) {
        for (unsigned j = pick + 1; j < MOCK_BUS_QUEUE; ++j)
            if (inbox[j].used && inbox[j].due_ms <= s_clock_ms) { pick = j; break; }
    }
    mock_frame_t *slot = &inbox[pick];
    if (slot->length > capacity) { slot->used = false; return false; }
    memcpy(payload, slot->bytes, slot->length);
    *length = slot->length;
    if (rssi_dbm) *rssi_dbm = -80 - (int)(s_selected * 3);
    slot->used = false;
    return true;
}

static uint8_t mock_version(void) { return 0x12; }

static const mesh_radio_t s_mock_radio = {
    .name = "mock",
    .init = mock_init,
    .send = mock_send,
    .poll = mock_poll,
    .version = mock_version,
    .settings = NULL,
};

const mesh_radio_t *mock_bus_radio(void) { return &s_mock_radio; }
