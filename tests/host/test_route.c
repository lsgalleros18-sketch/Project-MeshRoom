#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "mesh_crypto.h"
#include "mesh_route.h"

int main(void)
{
    uint8_t priv[32], pub[64];
    memset(priv, 0, sizeof priv);
    priv[0] = 7; priv[31] = 9;
    assert(mesh_crypto_identity_public(priv, pub));

    /* ---- record format round trip ---- */
    mesh_route_link_t links[2] = {
        { .neighbor = 2, .cost = 3, .flags = MESH_ROUTE_FLAG_TWO_WAY },
        { .neighbor = 3, .cost = 5, .flags = 0 },
    };
    mesh_route_record_t rec = {
        .origin = 1, .seq = 42, .issued = 1000, .num_links = 2,
    };
    memcpy(rec.links, links, sizeof links);

    uint8_t msg[256]; size_t msg_len = 0;
    assert(mesh_route_signed_bytes(rec.origin, rec.seq, rec.issued, rec.links, rec.num_links,
                                  msg, sizeof msg, &msg_len));
    uint8_t sig[64];
    assert(mesh_crypto_identity_sign(priv, msg, msg_len, sig));

    uint8_t buf[256]; size_t buf_len = 0;
    assert(mesh_route_encode(&rec, sig, buf, sizeof buf, &buf_len));

    mesh_route_record_t dec; const uint8_t *dsig;
    assert(mesh_route_decode(buf, buf_len, &dec, &dsig));
    assert(dec.origin == 1 && dec.seq == 42 && dec.issued == 1000 && dec.num_links == 2);
    assert(dec.links[0].neighbor == 2 && dec.links[0].cost == 3);
    assert(dec.links[1].neighbor == 3 && dec.links[1].cost == 5);
    assert(mesh_route_verify(&dec, dsig, pub));

    /* tampered record must not verify */
    uint8_t bad[256]; memcpy(bad, buf, buf_len); bad[3] ^= 1;
    mesh_route_record_t dec2; const uint8_t *dsig2;
    if (mesh_route_decode(bad, buf_len, &dec2, &dsig2)) {
        assert(!mesh_route_verify(&dec2, dsig2, pub));
    }

    /* malformed inputs rejected */
    assert(!mesh_route_decode(NULL, buf_len, &dec, &dsig));
    assert(!mesh_route_decode(buf, 0, &dec, &dsig));
    assert(!mesh_route_decode(buf, buf_len - 1, &dec, &dsig));

    /* ---- table observe: newer seq wins ---- */
    mesh_route_table_t t; mesh_route_table_init(&t);
    mesh_route_record_t r1 = { .origin = 1, .seq = 1, .issued = 10, .num_links = 1 };
    r1.links[0] = (mesh_route_link_t){ .neighbor = 2, .cost = 4, .flags = 0 };
    assert(mesh_route_table_observe(&t, &r1, 0));
    mesh_route_record_t r1b = r1; r1b.seq = 1; /* same seq: refused */
    assert(!mesh_route_table_observe(&t, &r1b, 0));
    mesh_route_record_t r1c = r1; r1c.seq = 2; r1c.links[0].cost = 2;
    assert(mesh_route_table_observe(&t, &r1c, 0));
    /* origin 1 now has cost 2 */
    assert(t.entries[0].links[0].cost == 2);

    /* ---- Dijkstra on a small graph ----
     * 1 --3--> 2 --2--> 4
     * 1 --10-> 3 --1--> 4
     * shortest 1->4 = 5 via 2 */
    mesh_route_table_t g; mesh_route_table_init(&g);
    mesh_route_record_t a = { .origin = 1, .seq = 1, .issued = 1, .num_links = 2 };
    a.links[0] = (mesh_route_link_t){ 2, 3, 0 };
    a.links[1] = (mesh_route_link_t){ 3, 10, 0 };
    mesh_route_record_t b = { .origin = 2, .seq = 1, .issued = 1, .num_links = 1 };
    b.links[0] = (mesh_route_link_t){ 4, 2, 0 };
    mesh_route_record_t c = { .origin = 3, .seq = 1, .issued = 1, .num_links = 1 };
    c.links[0] = (mesh_route_link_t){ 4, 1, 0 };
    mesh_route_record_t d = { .origin = 4, .seq = 1, .issued = 1, .num_links = 0 };
    assert(mesh_route_table_observe(&g, &a, 0));
    assert(mesh_route_table_observe(&g, &b, 0));
    assert(mesh_route_table_observe(&g, &c, 0));
    assert(mesh_route_table_observe(&g, &d, 0));

    uint16_t ids[MESH_ROUTE_MAX_NODES]; size_t n = 0;
    uint16_t nh[MESH_ROUTE_MAX_NODES]; uint8_t cst[MESH_ROUTE_MAX_NODES];
    assert(mesh_route_table_dijkstra(&g, 1, ids, &n, nh, cst));
    /* find index of node 4 */
    size_t i4 = n;
    for (size_t i = 0; i < n; ++i) if (ids[i] == 4) { i4 = i; break; }
    assert(i4 < n);
    assert(cst[i4] == 5);
    assert(nh[i4] == 2); /* first hop toward 4 is node 2 */

    /* ---- hysteresis: switch only when meaningfully better ---- */
    assert(mesh_route_hysteresis_switch(0, MESH_ROUTE_COST_INF, 2, 5, MESH_ROUTE_HYSTERESIS)); /* no current */
    assert(!mesh_route_hysteresis_switch(2, 5, 3, 4, MESH_ROUTE_HYSTERESIS)); /* 4+2 not < 5 */
    assert(mesh_route_hysteresis_switch(2, 5, 3, 2, MESH_ROUTE_HYSTERESIS)); /* 2+2 < 5 */
    assert(!mesh_route_hysteresis_switch(2, 5, 0, MESH_ROUTE_COST_INF, MESH_ROUTE_HYSTERESIS)); /* candidate none */

    /* next_hop applies hysteresis against cache */
    mesh_route_table_t h; mesh_route_table_init(&h);
    /* single path 1->2 cost 5 */
    mesh_route_record_t h1 = { .origin = 1, .seq = 1, .issued = 1, .num_links = 1 };
    h1.links[0] = (mesh_route_link_t){ 2, 5, 0 };
    mesh_route_record_t h2 = { .origin = 2, .seq = 1, .issued = 1, .num_links = 0 };
    mesh_route_table_observe(&h, &h1, 0);
    mesh_route_table_observe(&h, &h2, 0);
    assert(mesh_route_table_next_hop(&h, 1, 2, MESH_ROUTE_HYSTERESIS) == 2);

    /* ---- broken link removal reroutes ---- */
    {
        mesh_route_table_t t; mesh_route_table_init(&t);
        mesh_route_record_t a = { .origin = 1, .seq = 1, .issued = 1, .num_links = 1 };
        a.links[0] = (mesh_route_link_t){ 2, 3, 0 };
        mesh_route_record_t b = { .origin = 2, .seq = 1, .issued = 1, .num_links = 1 };
        b.links[0] = (mesh_route_link_t){ 4, 2, 0 };
        mesh_route_record_t c = { .origin = 4, .seq = 1, .issued = 1, .num_links = 0 };
        assert(mesh_route_table_observe(&t, &a, 0));
        assert(mesh_route_table_observe(&t, &b, 0));
        assert(mesh_route_table_observe(&t, &c, 0));
        uint16_t ids[MESH_ROUTE_MAX_NODES]; size_t n = 0;
        uint16_t nh[MESH_ROUTE_MAX_NODES]; uint8_t cst[MESH_ROUTE_MAX_NODES];
        assert(mesh_route_table_dijkstra(&t, 1, ids, &n, nh, cst));
        size_t i4 = n; for (size_t i = 0; i < n; ++i) if (ids[i] == 4) i4 = i;
        assert(i4 < n && nh[i4] == 2);
        /* break the link: remove node 2 */
        assert(mesh_route_table_remove(&t, 2));
        uint16_t nh2[MESH_ROUTE_MAX_NODES]; uint8_t cst2[MESH_ROUTE_MAX_NODES];
        size_t n2 = 0;
        if (mesh_route_table_dijkstra(&t, 1, ids, &n2, nh2, cst2)) {
            size_t i4b = n2; for (size_t i = 0; i < n2; ++i) if (ids[i] == 4) i4b = i;
            if (i4b < n2) assert(nh2[i4b] == 0 || cst2[i4b] >= MESH_ROUTE_COST_INF);
        }
    }

    /* ---- unauthenticated record rejected (no pin): host verifies via route_verify ---- */
    {
        uint8_t priv[32], pub[64]; memset(priv, 0, sizeof priv); priv[0] = 7; priv[31] = 9;
        assert(mesh_crypto_identity_public(priv, pub));
        mesh_route_link_t links[1] = { { .neighbor = 2, .cost = 3, .flags = 0 } };
        mesh_route_record_t rec = { .origin = 1, .seq = 7, .issued = 5, .num_links = 1 };
        memcpy(rec.links, links, sizeof links);
        uint8_t msg[256]; size_t msg_len = 0;
        assert(mesh_route_signed_bytes(rec.origin, rec.seq, rec.issued, rec.links, rec.num_links,
                                      msg, sizeof msg, &msg_len));
        uint8_t sig[64]; assert(mesh_crypto_identity_sign(priv, msg, msg_len, sig));
        /* verify against a different key must fail */
        uint8_t other_pub[64]; memset(other_pub, 0, sizeof other_pub); other_pub[0] = 1;
        assert(!mesh_route_verify(&rec, sig, other_pub));
        assert(mesh_route_verify(&rec, sig, pub));
    }

    /* ---- removal invalidates cached route entries ---- */
    {
        mesh_route_table_t t; mesh_route_table_init(&t);
        mesh_route_record_t a = { .origin = 1, .seq = 1, .issued = 1, .num_links = 1 };
        a.links[0] = (mesh_route_link_t){ 2, 3, 0 };
        mesh_route_record_t b = { .origin = 2, .seq = 1, .issued = 1, .num_links = 1 };
        b.links[0] = (mesh_route_link_t){ 3, 2, 0 };
        mesh_route_record_t c = { .origin = 3, .seq = 1, .issued = 1, .num_links = 0 };
        assert(mesh_route_table_observe(&t, &a, 0));
        assert(mesh_route_table_observe(&t, &b, 0));
        assert(mesh_route_table_observe(&t, &c, 0));
        /* populate cache */
        assert(mesh_route_table_next_hop(&t, 1, 3, MESH_ROUTE_HYSTERESIS) == 2);
        /* cache entry present */
        bool found = false;
        for (size_t i = 0; i < MESH_ROUTE_TABLE_SIZE; ++i)
            if (t.cache[i].used && t.cache[i].src == 1 && t.cache[i].dst == 3) found = true;
        assert(found);
        /* remove node 2 */
        assert(mesh_route_table_remove(&t, 2));
        /* cache invalidated */
        for (size_t i = 0; i < MESH_ROUTE_TABLE_SIZE; ++i)
            if (t.cache[i].used && (t.cache[i].src == 2 || t.cache[i].dst == 2 ||
                                     t.cache[i].next_hop == 2))
                assert(false);
        /* next_hop no longer routes through 2 */
        uint16_t nh = mesh_route_table_next_hop(&t, 1, 3, MESH_ROUTE_HYSTERESIS);
        assert(nh == 0);
    }

    /* ---- should_relay: routing with flood fallback ---- */
    {
        mesh_route_table_t t; mesh_route_table_init(&t);
        mesh_route_record_t a = { .origin = 1, .seq = 1, .issued = 1, .num_links = 1 };
        a.links[0] = (mesh_route_link_t){ 2, 3, 0 };
        mesh_route_record_t b = { .origin = 2, .seq = 1, .issued = 1, .num_links = 1 };
        b.links[0] = (mesh_route_link_t){ 3, 2, 0 };
        mesh_route_record_t c = { .origin = 3, .seq = 1, .issued = 1, .num_links = 0 };
        assert(mesh_route_table_observe(&t, &a, 0));
        assert(mesh_route_table_observe(&t, &b, 0));
        assert(mesh_route_table_observe(&t, &c, 0));
        mesh_v3_frame_t f = { .destination_node = 3, .origin_node = 1, .tx_node = 1,
                              .remaining_hops = 3 };
        /* node 2 is the next hop from 1 toward 3: it relays */
        assert(mesh_route_should_relay(&t, 2, &f));
        /* node 3 is the destination: does not relay */
        assert(!mesh_route_should_relay(&t, 3, &f));
        /* node 1 is the origin: does not relay */
        assert(!mesh_route_should_relay(&t, 1, &f));
        /* unknown route (no table entry for src): flood fallback relays */
        mesh_route_table_t empty; mesh_route_table_init(&empty);
        assert(mesh_route_should_relay(&empty, 2, &f));
        /* broadcast always floods (when relay conditions hold) */
        mesh_v3_frame_t bf = { .destination_node = 0, .origin_node = 1, .tx_node = 1,
                               .remaining_hops = 3 };
        assert(mesh_route_should_relay(&empty, 2, &bf));
        /* no hop left: never relay */
        mesh_v3_frame_t nf = f; nf.remaining_hops = 1;
        assert(!mesh_route_should_relay(&t, 2, &nf));
    }

    /* ---- time-based expiry removes stale entries ---- */
    {
        mesh_route_table_t t; mesh_route_table_init(&t);
        mesh_route_record_t a = { .origin = 1, .seq = 1, .issued = 1, .num_links = 0 };
        assert(mesh_route_table_observe(&t, &a, 1000));
        assert(t.entries[0].used);
        /* not expired yet */
        mesh_route_table_expire(&t, 1000 + 1000, MESH_ROUTE_RECORD_TTL_MS);
        assert(t.entries[0].used);
        /* expired after TTL */
        mesh_route_table_expire(&t, 1000 + MESH_ROUTE_RECORD_TTL_MS + 1, MESH_ROUTE_RECORD_TTL_MS);
        assert(!t.entries[0].used);
    }

    /* ---- record acceptance ---- */
    {
        mesh_route_record_t ok = { .origin = 5, .seq = 1, .issued = 1, .num_links = 1 };
        ok.links[0] = (mesh_route_link_t){ .neighbor = 7, .cost = 50, .flags = MESH_ROUTE_FLAG_TWO_WAY };
        assert(mesh_route_record_acceptable(&ok, 5));
        assert(!mesh_route_record_acceptable(&ok, 6));
        ok.links[0].neighbor = 5;
        assert(!mesh_route_record_acceptable(&ok, 5));
    }

    /* ---- wired flow: signed records -> verified table -> next hop ----
     * Each node signs and encodes its own record as protocol_handlers does;
     * 1 --2-- 2 --2-- 3. */
    {
        uint8_t keys[4][32], pubs[4][64];
        for (uint16_t node = 1; node <= 3; ++node) {
            memset(keys[node], 0, sizeof keys[node]);
            keys[node][0] = (uint8_t)node; keys[node][31] = (uint8_t)(node + 5);
            assert(mesh_crypto_identity_public(keys[node], pubs[node]));
        }
        mesh_route_record_t records[4];
        uint8_t payloads[4][128]; size_t payload_lengths[4];
        for (uint16_t node = 1; node <= 3; ++node) {
            memset(&records[node], 0, sizeof records[node]);
            records[node].origin = node; records[node].seq = 10 + node;
            records[node].issued = 100 + node;
            if (node == 1) records[node].links[records[node].num_links++] =
                (mesh_route_link_t){ 2, 2, MESH_ROUTE_FLAG_TWO_WAY };
            if (node == 2) {
                records[node].links[records[node].num_links++] =
                    (mesh_route_link_t){ 1, 2, MESH_ROUTE_FLAG_TWO_WAY };
                records[node].links[records[node].num_links++] =
                    (mesh_route_link_t){ 3, 2, MESH_ROUTE_FLAG_TWO_WAY };
            }
            if (node == 3) records[node].links[records[node].num_links++] =
                (mesh_route_link_t){ 2, 2, MESH_ROUTE_FLAG_TWO_WAY };
            uint8_t message[256], signature[64]; size_t message_len = 0;
            assert(mesh_route_signed_bytes(node, records[node].seq, records[node].issued,
                                           records[node].links, records[node].num_links,
                                           message, sizeof message, &message_len));
            assert(mesh_crypto_identity_sign(keys[node], message, message_len, signature));
            assert(mesh_route_encode(&records[node], signature, payloads[node],
                                     sizeof payloads[node], &payload_lengths[node]));
        }
        mesh_route_table_t t; mesh_route_table_init(&t);
        for (uint16_t node = 1; node <= 3; ++node) {
            mesh_route_record_t decoded; const uint8_t *signature = NULL;
            assert(mesh_route_decode(payloads[node], payload_lengths[node], &decoded, &signature));
            assert(mesh_route_record_acceptable(&decoded, node));
            assert(mesh_route_verify(&decoded, signature, pubs[node]));
            /* A wrong pinned key must be dropped, as handle_route_frame does. */
            assert(!mesh_route_verify(&decoded, signature, pubs[node == 1 ? 2 : 1]));
            assert(mesh_route_table_observe(&t, &decoded, 1000));
            /* A replayed sequence must not replace the entry. */
            assert(!mesh_route_table_observe(&t, &decoded, 1000));
        }
        /* Node 2 relays from 1 toward 3; node 1 keeps flooding when unknown. */
        mesh_v3_frame_t f = { .destination_node = 3, .origin_node = 1, .tx_node = 1,
                              .remaining_hops = 3 };
        assert(mesh_route_should_relay(&t, 2, &f));
        assert(!mesh_route_should_relay(&t, 1, &f));
        /* A relayed copy from node 2 is for node 3: node 2 does not relay twice. */
        f.tx_node = 2; f.remaining_hops = 2;
        assert(mesh_route_should_relay(&t, 3, &f) == false);
        assert(mesh_route_should_relay(&t, 4, &f) == false); /* not the next hop */
        /* After the TTL, every entry is gone and relay falls back to flood. */
        mesh_route_table_expire(&t, 1000 + MESH_ROUTE_RECORD_TTL_MS + 1,
                                MESH_ROUTE_RECORD_TTL_MS);
        assert(mesh_route_table_next_hop(&t, 1, 3, MESH_ROUTE_HYSTERESIS) == 0);
        assert(mesh_route_should_relay(&t, 4, &f));
    }

    printf("test_route: OK\n");
    return 0;
}
