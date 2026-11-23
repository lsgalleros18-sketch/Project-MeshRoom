/* Host simulation of the frame path: the same mesh_node pipeline the firmware
 * runs, over an in-memory radio bus. Covers flood, relay, hop limit, duplicates,
 * tamper and replay without hardware. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "mesh_node.h"
#include "mock_radio.h"

#define NODES 6
#define DEDUP_ENTRIES 64

static const mesh_crypto_key_t s_key = {{
    0x11,0x22,0x33,0x44,0x55,0x66,0x77,0x88,0x99,0xaa,0xbb,0xcc,0xdd,0xee,0xf0,0x01,
    0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f,0x10,0x11
}};

typedef struct {
    mesh_node_t node;
    mesh_dedup_entry_t entries[DEDUP_ENTRIES];
    uint16_t self;
    uint64_t next_seq;
    uint64_t next_nonce;
    unsigned delivered;
    unsigned duplicate_seen;
    unsigned unauthenticated;
    unsigned replay;
    bool last_broadcast;
    char last_text[MESH_V3_MAX_TEXT_BYTES + 1];
    uint16_t last_ack_origin;
    uint64_t last_ack_seq;
} sim_node_t;

static sim_node_t s_sim[NODES];

static void nodes_reset(void)
{
    mock_bus_reset();
    for (unsigned i = 0; i < NODES; ++i) {
        sim_node_t *node = &s_sim[i];
        memset(node, 0, sizeof *node);
        node->self = (uint16_t)(i + 1);
        node->next_seq = 1;
        node->next_nonce = 1;
        mesh_node_init(&node->node, node->self, &s_key, node->entries, DEDUP_ENTRIES);
    }
}

static void chain_topology(void)
{
    mock_bus_link_all(false);
    for (unsigned i = 0; i + 1 < NODES; ++i) {
        mock_bus_set_link(i, i + 1, true);
        mock_bus_set_link(i + 1, i, true);
    }
}

static void seal_and_send(sim_node_t *node, mesh_v3_frame_t *frame)
{
    uint8_t bytes[MESH_V3_MAX_FRAME];
    size_t length = 0;
    frame->tx_node = node->self;
    frame->nonce_prefix = 0x1000u + node->self;
    frame->nonce_counter = node->next_nonce++;
    assert(mesh_node_seal(&s_key, frame, bytes, sizeof bytes, &length));
    mock_bus_select(node->self - 1);
    (void)mock_bus_radio()->send(bytes, length);
}

static void send_data(sim_node_t *node, uint16_t destination, uint8_t hop_limit, uint64_t seq)
{
    mesh_v3_frame_t frame = { .type = MESH_TYPE_DATA,
        .flags = destination ? 0 : MESH_V3_FLAG_BROADCAST,
        .destination_node = destination, .origin_node = node->self, .origin_seq = seq,
        .origin_hop_limit = hop_limit, .remaining_hops = hop_limit };
    uint8_t encoded[MESH_V3_MAX_PAYLOAD];
    size_t encoded_length = 0;
    assert(mesh_v3_payload_encode("Tester", "hello mesh", encoded, sizeof encoded, &encoded_length));
    frame.payload_length = (uint8_t)encoded_length;
    memcpy(frame.payload, encoded, encoded_length);
    seal_and_send(node, &frame);
}

static void send_ack(sim_node_t *node, uint16_t origin_node, uint64_t origin_seq)
{
    mesh_v3_frame_t frame = { .type = MESH_TYPE_ACK, .destination_node = origin_node,
        .origin_node = node->self, .origin_seq = node->next_seq++,
        .origin_hop_limit = MESH_V3_MAX_HOP_LIMIT, .remaining_hops = MESH_V3_MAX_HOP_LIMIT,
        .payload_length = MESH_V3_ACK_PAYLOAD_SIZE };
    assert(mesh_v3_ack_encode(origin_node, origin_seq, frame.payload));
    seal_and_send(node, &frame);
}

static void pump(unsigned rounds)
{
    for (unsigned round = 0; round < rounds; ++round) {
        mock_bus_advance(5);
        for (unsigned i = 0; i < NODES; ++i) {
            sim_node_t *node = &s_sim[i];
            for (;;) {
                uint8_t bytes[MESH_V3_MAX_FRAME];
                size_t length = 0;
                int rssi = 0;
                mock_bus_select(i);
                if (!mock_bus_radio()->poll(bytes, sizeof bytes, &length, &rssi)) break;
                mesh_v3_frame_t frame;
                mesh_node_result_t result = mesh_node_receive(&node->node, bytes, length,
                                                              round * 5u, &frame);
                if (result.status == MESH_NODE_UNAUTHENTICATED) { ++node->unauthenticated; continue; }
                if (result.status == MESH_NODE_REPLAY) { ++node->replay; continue; }
                if (result.status != MESH_NODE_ACCEPTED && result.status != MESH_NODE_DUPLICATE) continue;
                if (result.status == MESH_NODE_DUPLICATE) ++node->duplicate_seen;
                if (result.deliver) {
                    if (frame.type == MESH_TYPE_ACK) {
                        uint16_t origin = 0;
                        uint64_t seq = 0;
                        if (mesh_v3_ack_decode(frame.payload, frame.payload_length, &origin, &seq)) {
                            node->last_ack_origin = frame.origin_node; /* who acknowledged */
                            node->last_ack_seq = seq;
                        }
                    } else {
                        mesh_data_view_t view;
                        if (mesh_v3_payload_decode(frame.payload, frame.payload_length, &view)) {
                            ++node->delivered;
                            node->last_broadcast = frame.destination_node == 0;
                            memcpy(node->last_text, view.text, view.text_length);
                            node->last_text[view.text_length] = 0;
                        }
                    }
                }
                if (result.acknowledge) send_ack(node, frame.origin_node, frame.origin_seq);
                if (result.relay) {
                    assert(result.delay_ms >= 50 && result.delay_ms <= 300);
                    assert(mesh_relay_forward(&frame, node->self));
                    seal_and_send(node, &frame);
                }
            }
        }
    }
}

/* Flood across a six-node chain: four hops reach node 5, never node 6. */
static void test_flood_chain(void)
{
    nodes_reset();
    chain_topology();
    send_data(&s_sim[0], 0, 4, 100);
    pump(200);
    for (unsigned i = 1; i <= 4; ++i) {
        assert(s_sim[i].delivered == 1);
        assert(s_sim[i].last_broadcast);
        assert(strcmp(s_sim[i].last_text, "hello mesh") == 0);
    }
    assert(s_sim[5].delivered == 0);
}

/* A direct message reaches the fourth node and its ACK comes back three hops. */
static void test_direct_and_ack(void)
{
    nodes_reset();
    chain_topology();
    send_data(&s_sim[0], 4, 4, 200);
    pump(200);
    assert(s_sim[3].delivered == 1);
    assert(!s_sim[3].last_broadcast);
    assert(s_sim[1].delivered == 0 && s_sim[2].delivered == 0 && s_sim[4].delivered == 0);
    assert(s_sim[0].last_ack_origin == 4);
    assert(s_sim[0].last_ack_seq == 200);
}

/* A hop limit of one is heard by the neighbour only. */
static void test_hop_limit_one(void)
{
    nodes_reset();
    chain_topology();
    send_data(&s_sim[0], 0, 1, 300);
    pump(50);
    assert(s_sim[1].delivered == 1);
    assert(s_sim[2].delivered == 0);
}

/* Fully connected flood: every node shows the message exactly once even though
 * every node relays it to every other node. */
static void test_flood_mesh_displays_once(void)
{
    nodes_reset();
    send_data(&s_sim[0], 0, 4, 400);
    pump(400);
    for (unsigned i = 1; i < NODES; ++i) assert(s_sim[i].delivered == 1);
    /* The origin hears relayed copies of its own frame and ignores them. */
    assert(s_sim[0].delivered == 0);
}

/* Every frame delivered twice must still display once: the replay window
 * rejects the byte-identical copy before it can reach the duplicate cache. */
static void test_duplication_displays_once(void)
{
    nodes_reset();
    chain_topology();
    mock_bus_configure(0, 100, 7);
    send_data(&s_sim[0], 0, 4, 500);
    pump(400);
    for (unsigned i = 1; i <= 4; ++i) assert(s_sim[i].delivered == 1);
}

/* Loss must not hang, loop or display a frame twice. A single broadcast is not
 * retried, so delivery may legitimately be partial. */
static void test_loss_is_safe(void)
{
    nodes_reset();
    chain_topology();
    mock_bus_configure(30, 0, 7);
    send_data(&s_sim[0], 0, 4, 600);
    pump(200);
    unsigned total = 0;
    for (unsigned i = 1; i < NODES; ++i) {
        assert(s_sim[i].delivered <= 1);
        total += s_sim[i].delivered;
    }
    assert(total <= 4);
    assert(s_sim[0].delivered == 0);
}

/* A tampered frame is rejected and does not consume the replay window. */
static void test_tamper_does_not_burn_nonce(void)
{
    nodes_reset();
    mock_bus_link_all(false);
    mock_bus_set_link(0, 1, true);
    mesh_v3_frame_t frame = { .type = MESH_TYPE_DATA, .destination_node = 2,
        .origin_node = 1, .origin_seq = 600, .tx_node = 1,
        .origin_hop_limit = 2, .remaining_hops = 2 };
    uint8_t encoded[MESH_V3_MAX_PAYLOAD];
    size_t encoded_length = 0;
    assert(mesh_v3_payload_encode("Tester", "secret text", encoded, sizeof encoded, &encoded_length));
    frame.payload_length = (uint8_t)encoded_length;
    memcpy(frame.payload, encoded, encoded_length);

    uint8_t bytes[MESH_V3_MAX_FRAME];
    size_t length = 0;
    frame.nonce_prefix = 0x1001;
    frame.nonce_counter = 42;
    assert(mesh_node_seal(&s_key, &frame, bytes, sizeof bytes, &length));

    uint8_t tampered[MESH_V3_MAX_FRAME];
    memcpy(tampered, bytes, length);
    tampered[MESH_V3_OFF_PAYLOAD] ^= 0x01;
    mock_bus_select(0);
    (void)mock_bus_radio()->send(tampered, length);
    pump(20);
    assert(s_sim[1].unauthenticated == 1 && s_sim[1].delivered == 0);

    /* The genuine frame with the same counter must still be accepted. */
    mock_bus_select(0);
    (void)mock_bus_radio()->send(bytes, length);
    pump(20);
    assert(s_sim[1].delivered == 1);

    /* A byte-identical replay is refused. */
    mock_bus_select(0);
    (void)mock_bus_radio()->send(bytes, length);
    pump(20);
    assert(s_sim[1].replay == 1 && s_sim[1].delivered == 1);
}

int main(void)
{
    test_flood_chain();
    test_direct_and_ack();
    test_hop_limit_one();
    test_flood_mesh_displays_once();
    test_duplication_displays_once();
    test_loss_is_safe();
    test_tamper_does_not_burn_nonce();
    printf("mesh simulation: all scenarios passed\n");
    return 0;
}
