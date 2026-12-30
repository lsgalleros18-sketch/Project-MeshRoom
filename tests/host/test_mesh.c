/* Host simulation of the frame path: the same mesh_node pipeline the firmware
 * runs, over an in-memory radio bus. Covers flood, relay, hop limit, duplicates,
 * tamper and replay without hardware. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "mesh_node.h"
#include "mesh_protocol.h"
#include "mock_radio.h"

#define NODES 6
#define NODES_MAX 20
#define DEDUP_ENTRIES 64

static const mesh_crypto_key_t s_key = {{
    0x11,0x22,0x33,0x44,0x55,0x66,0x77,0x88,0x99,0xaa,0xbb,0xcc,0xdd,0xee,0xf0,0x01,
    0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f,0x10,0x11
}};

typedef struct {
    mesh_node_t node;
    mesh_dedup_entry_t entries[DEDUP_ENTRIES];
    uint16_t self;
    uint32_t nonce_prefix;
    uint64_t next_seq;
    uint64_t next_nonce;
    unsigned delivered;
    unsigned duplicate_seen;
    unsigned unauthenticated;
    unsigned replay;
    unsigned id_clash;
    bool last_broadcast;
    char last_text[MESH_V3_MAX_TEXT_BYTES + 1];
    uint16_t last_ack_origin;
    uint64_t last_ack_seq;
} sim_node_t;

static sim_node_t s_sim[NODES_MAX];
static unsigned s_count = NODES;

static void nodes_reset_n(unsigned count)
{
    s_count = count;
    mock_bus_reset();
    for (unsigned i = 0; i < count; ++i) {
        sim_node_t *node = &s_sim[i];
        memset(node, 0, sizeof *node);
        node->self = (uint16_t)(i + 1);
        node->nonce_prefix = 0x1000u + node->self;
        node->next_seq = 1;
        node->next_nonce = 1;
        mesh_node_init(&node->node, node->self, node->nonce_prefix, &s_key,
                       node->entries, DEDUP_ENTRIES);
    }
}

static void nodes_reset(void) { nodes_reset_n(NODES); }

static void chain_topology(void)
{
    mock_bus_link_all(false);
    for (unsigned i = 0; i + 1 < s_count; ++i) {
        mock_bus_set_link(i, i + 1, true);
        mock_bus_set_link(i + 1, i, true);
    }
}

static void seal_and_send(sim_node_t *node, mesh_v3_frame_t *frame)
{
    uint8_t bytes[MESH_V3_MAX_FRAME];
    size_t length = 0;
    frame->tx_node = node->self;
    frame->nonce_prefix = node->nonce_prefix;
    frame->nonce_counter = node->next_nonce++;
    assert(mesh_node_seal(&s_key, frame, bytes, sizeof bytes, &length));
    mock_bus_select(node->self - 1);
    (void)mock_bus_radio()->send(bytes, length);
}

static void send_data_to(sim_node_t *node, uint16_t destination, uint8_t hop_limit,
                         uint64_t seq, const char *to)
{
    mesh_v3_frame_t frame = { .type = MESH_TYPE_DATA,
        .flags = destination ? 0 : MESH_V3_FLAG_BROADCAST,
        .destination_node = destination, .origin_node = node->self, .origin_seq = seq,
        .origin_hop_limit = hop_limit, .remaining_hops = hop_limit };
    uint8_t encoded[MESH_V3_MAX_PAYLOAD];
    size_t encoded_length = 0;
    assert(mesh_v3_payload_encode_to("Tester", "hello mesh", to, encoded, sizeof encoded,
                                     &encoded_length));
    frame.payload_length = (uint8_t)encoded_length;
    memcpy(frame.payload, encoded, encoded_length);
    seal_and_send(node, &frame);
}

static void send_data(sim_node_t *node, uint16_t destination, uint8_t hop_limit, uint64_t seq)
{
    send_data_to(node, destination, hop_limit, seq, NULL);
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
        for (unsigned i = 0; i < s_count; ++i) {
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
                if (result.status == MESH_NODE_ID_CLASH) { ++node->id_clash; continue; }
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
    for (unsigned i = 1; i < s_count; ++i) assert(s_sim[i].delivered == 1);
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
    for (unsigned i = 1; i < s_count; ++i) {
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

/* C.2/C.3: collisions drop frames and reordering reorders them, but a
 * broadcast is still delivered at most once per node and never stalls. */
static void test_collision_and_reorder(void)
{
    nodes_reset();
    mock_bus_configure_collision(25);
    mock_bus_configure_reorder(50);
    send_data(&s_sim[0], 0, 4, 700);
    pump(300);
    unsigned heard = 0;
    for (unsigned i = 1; i < s_count; ++i) {
        assert(s_sim[i].delivered <= 1);
        heard += s_sim[i].delivered;
    }
    assert(heard > 0);
}

/* C.2: a one-way link still delivers away from the sender and nothing comes
 * back — the relay and the ACK both die at the cut. */
static void test_asymmetric_link(void)
{
    nodes_reset();
    mock_bus_link_all(false);
    mock_bus_set_link(0, 1, true);   /* A -> B only */
    mock_bus_set_link(1, 2, true);   /* B -> C only */
    send_data(&s_sim[0], 0, 4, 900);
    pump(200);
    assert(s_sim[1].delivered == 1);
    assert(s_sim[2].delivered == 1);
    assert(s_sim[0].delivered == 0);

    /* A direct message arrives, but its ACK cannot cross the same cut. */
    send_data(&s_sim[0], 3, 4, 901);
    pump(200);
    assert(s_sim[2].delivered == 2);
    assert(s_sim[0].last_ack_origin == 0);
}

/* C.2: a frame that lands while the receiver is transmitting is lost. */
static void test_half_duplex(void)
{
    nodes_reset();
    mock_bus_link_all(false);
    mock_bus_set_link(0, 1, true);
    mock_bus_set_link(1, 0, true);
    mock_bus_configure_half_duplex(true);
    uint8_t noise[40] = {0};
    mock_bus_select(1);
    (void)mock_bus_radio()->send(noise, sizeof noise); /* B occupies the radio */
    send_data(&s_sim[0], 2, 4, 1000);
    pump(100);
    assert(s_sim[1].delivered == 0);

    /* Full duplex: the same exchange is heard. */
    nodes_reset();
    mock_bus_link_all(false);
    mock_bus_set_link(0, 1, true);
    mock_bus_set_link(1, 0, true);
    send_data(&s_sim[0], 2, 4, 1001);
    pump(100);
    assert(s_sim[1].delivered == 1);
}

/* C.2: two nodes out of earshot transmitting at once are both lost at the node
 * that hears them, and both arrive when they are spaced. */
static void test_hidden_terminals(void)
{
    nodes_reset();
    mock_bus_link_all(false);
    mock_bus_set_link(0, 1, true);
    mock_bus_set_link(1, 0, true);
    mock_bus_set_link(1, 2, true);
    mock_bus_set_link(2, 1, true);
    send_data(&s_sim[0], 0, 2, 900);   /* A and C at the same clock tick */
    send_data(&s_sim[2], 0, 2, 901);
    pump(100);
    assert(s_sim[1].delivered == 2);   /* without the model both arrive */

    nodes_reset();
    mock_bus_link_all(false);
    mock_bus_set_link(0, 1, true);
    mock_bus_set_link(1, 0, true);
    mock_bus_set_link(1, 2, true);
    mock_bus_set_link(2, 1, true);
    mock_bus_configure_hidden_terminals(true);
    send_data(&s_sim[0], 0, 2, 902);
    send_data(&s_sim[2], 0, 2, 903);
    pump(100);
    assert(s_sim[1].delivered == 0);   /* both annihilate at B */

    mock_bus_advance(20);
    send_data(&s_sim[0], 0, 2, 904);
    mock_bus_advance(20);
    send_data(&s_sim[2], 0, 2, 905);
    pump(100);
    assert(s_sim[1].delivered == 2);   /* spaced, both survive */
}

/* Part 4 scale: twenty nodes on a full mesh, one broadcast. Every other node
 * displays it exactly once and the origin never displays its own frame, even
 * though nineteen relays per node arrive behind the original. */
static void test_twenty_nodes(void)
{
    nodes_reset_n(NODES_MAX);
    send_data(&s_sim[0], 0, 4, 800);
    pump(400);
    for (unsigned i = 1; i < NODES_MAX; ++i) assert(s_sim[i].delivered == 1);
    assert(s_sim[0].delivered == 0);
}

/* A factory-reset node gets a new prefix and low counters again. The peer keeps
 * its old replay window, accepts the new prefix, and still rejects a replay of
 * the pre-reset frame. */
static void test_reset_prefix_replay(void)
{
    nodes_reset_n(2);
    mock_bus_link_all(false);
    mock_bus_set_link(0, 1, true);
    mock_bus_set_link(1, 0, true);

    mesh_v3_frame_t old = { .type = MESH_TYPE_DATA, .flags = MESH_V3_FLAG_BROADCAST,
        .origin_node = 1, .origin_seq = 700, .origin_hop_limit = 4, .remaining_hops = 4,
        .tx_node = 1, .nonce_prefix = 0x1001u, .nonce_counter = 100 };
    uint8_t encoded[MESH_V3_MAX_PAYLOAD]; size_t encoded_length = 0;
    assert(mesh_v3_payload_encode("Tester", "before reset", encoded, sizeof encoded,
                                  &encoded_length));
    old.payload_length = (uint8_t)encoded_length;
    memcpy(old.payload, encoded, encoded_length);
    uint8_t old_bytes[MESH_V3_MAX_FRAME]; size_t old_length = 0;
    assert(mesh_node_seal(&s_key, &old, old_bytes, sizeof old_bytes, &old_length));
    mock_bus_select(0);
    (void)mock_bus_radio()->send(old_bytes, old_length);
    pump(20);
    assert(s_sim[1].delivered == 1);

    /* Reset: new prefix, counters start low again. */
    s_sim[0].nonce_prefix = 0x22220001u;
    s_sim[0].next_seq = 1;
    s_sim[0].next_nonce = 1;
    mesh_v3_frame_t fresh = { .type = MESH_TYPE_DATA, .flags = MESH_V3_FLAG_BROADCAST,
        .origin_node = 1, .origin_seq = 1, .origin_hop_limit = 4, .remaining_hops = 4,
        .payload_length = (uint8_t)encoded_length };
    assert(mesh_v3_payload_encode("Tester", "after reset", encoded, sizeof encoded,
                                  &encoded_length));
    fresh.payload_length = (uint8_t)encoded_length;
    memcpy(fresh.payload, encoded, encoded_length);
    seal_and_send(&s_sim[0], &fresh);
    pump(20);
    assert(s_sim[1].delivered == 2);

    /* The pre-reset frame is still rejected under its old prefix window. */
    mock_bus_select(0);
    (void)mock_bus_radio()->send(old_bytes, old_length);
    pump(20);
    assert(s_sim[1].delivered == 2 && s_sim[1].replay == 1);
}

/* Duplicate node ID detection: an authenticated frame naming this node as
 * transmitter under another prefix is a clash, not traffic. A relayed echo of
 * our own frame and a forged clash frame stay ignored or unauthenticated. */
static void test_duplicate_node_id(void)
{
    nodes_reset_n(2);
    mock_bus_link_all(false);
    mock_bus_set_link(1, 0, true);
    mock_bus_set_link(0, 1, true);

    /* Node 2 transmits a frame that claims node 1's tx id under another prefix. */
    mesh_v3_frame_t clash = { .type = MESH_TYPE_DATA, .flags = MESH_V3_FLAG_BROADCAST,
        .origin_node = 1, .origin_seq = 50, .origin_hop_limit = 4, .remaining_hops = 4,
        .tx_node = 1, .nonce_prefix = 0x99990001u, .nonce_counter = 1 };
    uint8_t encoded[MESH_V3_MAX_PAYLOAD]; size_t encoded_length = 0;
    assert(mesh_v3_payload_encode("Tester", "spoof", encoded, sizeof encoded, &encoded_length));
    clash.payload_length = (uint8_t)encoded_length;
    memcpy(clash.payload, encoded, encoded_length);
    uint8_t bytes[MESH_V3_MAX_FRAME]; size_t length = 0;
    assert(mesh_node_seal(&s_key, &clash, bytes, sizeof bytes, &length));
    mock_bus_select(1);
    (void)mock_bus_radio()->send(bytes, length);
    pump(20);
    assert(s_sim[0].id_clash == 1 && s_sim[0].delivered == 0);

    /* Tampered copy: authentication still runs first, so it is not a clash. */
    uint8_t tampered[MESH_V3_MAX_FRAME];
    memcpy(tampered, bytes, length);
    tampered[MESH_V3_OFF_PAYLOAD] ^= 0x01;
    mock_bus_select(1);
    (void)mock_bus_radio()->send(tampered, length);
    pump(20);
    assert(s_sim[0].id_clash == 1 && s_sim[0].unauthenticated == 1);

    /* A normal relayed echo (origin self, tx another node) is still ignored. */
    mesh_v3_frame_t echo = { .type = MESH_TYPE_DATA, .flags = MESH_V3_FLAG_BROADCAST,
        .origin_node = 1, .origin_seq = 51, .origin_hop_limit = 4, .remaining_hops = 3,
        .tx_node = 2, .nonce_prefix = 0x1002u, .nonce_counter = 2 };
    echo.payload_length = (uint8_t)encoded_length;
    memcpy(echo.payload, encoded, encoded_length);
    assert(mesh_node_seal(&s_key, &echo, bytes, sizeof bytes, &length));
    mock_bus_select(1);
    (void)mock_bus_radio()->send(bytes, length);
    pump(20);
    assert(s_sim[0].id_clash == 1 && s_sim[0].delivered == 0);
}

/* A group frame is delivered once on this node, not once per account: the
 * per-account fan-out called back into itself until the stack ran out. */
static void test_group_delivers_once(void)
{
    assert(mesh_group_deliveries("#all") == 1);
    assert(mesh_group_deliveries("#team") == 0);
    assert(mesh_group_deliveries("alice@1234") == 0);
    assert(mesh_group_deliveries(NULL) == 0);
}

/* A `#all` frame reaches every other node once. One entry per node is the
 * whole fix: the old per-account fan-out could show it again per account. */
static void test_group_frame_delivers_once(void)
{
    nodes_reset();
    send_data_to(&s_sim[0], 0, 4, 700, "#all");
    pump(400);
    for (unsigned i = 1; i < s_count; ++i) assert(s_sim[i].delivered == 1);
    assert(s_sim[0].delivered == 0);
}

int main(void)
{
    test_group_delivers_once();
    test_group_frame_delivers_once();
    test_reset_prefix_replay();
    test_duplicate_node_id();
    test_flood_chain();
    test_direct_and_ack();
    test_hop_limit_one();
    test_flood_mesh_displays_once();
    test_duplication_displays_once();
    test_loss_is_safe();
    test_tamper_does_not_burn_nonce();
    test_collision_and_reorder();
    test_asymmetric_link();
    test_half_duplex();
    test_hidden_terminals();
    test_twenty_nodes();
    printf("mesh simulation: all scenarios passed\n");
    return 0;
}
