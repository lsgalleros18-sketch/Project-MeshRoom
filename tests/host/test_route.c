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
    assert(mesh_route_table_observe(&t, &r1));
    mesh_route_record_t r1b = r1; r1b.seq = 1; /* same seq: refused */
    assert(!mesh_route_table_observe(&t, &r1b));
    mesh_route_record_t r1c = r1; r1c.seq = 2; r1c.links[0].cost = 2;
    assert(mesh_route_table_observe(&t, &r1c));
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
    assert(mesh_route_table_observe(&g, &a));
    assert(mesh_route_table_observe(&g, &b));
    assert(mesh_route_table_observe(&g, &c));
    assert(mesh_route_table_observe(&g, &d));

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
    mesh_route_table_observe(&h, &h1);
    mesh_route_table_observe(&h, &h2);
    assert(mesh_route_table_next_hop(&h, 1, 2, MESH_ROUTE_HYSTERESIS) == 2);

    printf("test_route: OK\n");
    return 0;
}
