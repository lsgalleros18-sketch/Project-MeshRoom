#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "mesh_neighbour.h"

int main(void)
{
    mesh_neighbour_table_t table;
    mesh_neighbour_init(&table);
    assert(mesh_neighbour_live(&table) == 0);
    assert(mesh_neighbour_find(&table, 7) == NULL);

    /* First sample is kept as is; later ones smooth one eighth of the way. */
    assert(mesh_neighbour_observe(&table, 7, -90, 5, 1000));
    const mesh_neighbour_t *n = mesh_neighbour_find(&table, 7);
    assert(n != NULL && n->rssi_dbm == -90 && n->snr_db == 5 && n->missed == 0);
    assert(mesh_neighbour_observe(&table, 7, -80, -3, 2000));
    assert(n->rssi_dbm == -89 && n->snr_db == 4);

    /* Sweeping readings converge on the sample and settle there. */
    for (int i = 0; i < 64; ++i) assert(mesh_neighbour_observe(&table, 7, -110, 0, 3000));
    assert(n->rssi_dbm == -110 && n->snr_db == 0);

    /* Node 0 is not an identity. */
    assert(!mesh_neighbour_observe(&table, 0, -80, 0, 3000));

    /* One interval of silence is slack; each further interval is a miss, and
     * three misses clear the two-way confirmation. */
    mesh_neighbour_init(&table);
    assert(mesh_neighbour_observe(&table, 9, -85, 6, 0));
    mesh_neighbour_mark_two_way(&table, 9, true);
    assert(mesh_neighbour_two_way(&table) == 1);
    mesh_neighbour_tick(&table, MESH_HELLO_INTERVAL_MS - 1);
    assert(mesh_neighbour_find(&table, 9)->missed == 0);
    assert(mesh_neighbour_live(&table) == 1);
    mesh_neighbour_tick(&table, MESH_HELLO_INTERVAL_MS);
    assert(mesh_neighbour_find(&table, 9)->missed == 1);
    mesh_neighbour_tick(&table, 2u * MESH_HELLO_INTERVAL_MS);
    assert(mesh_neighbour_find(&table, 9)->missed == 2);
    assert(mesh_neighbour_find(&table, 9)->two_way);
    mesh_neighbour_tick(&table, 3u * MESH_HELLO_INTERVAL_MS);
    assert(mesh_neighbour_find(&table, 9)->missed == 3);
    assert(!mesh_neighbour_find(&table, 9)->two_way);
    assert(mesh_neighbour_live(&table) == 0);
    assert(mesh_neighbour_two_way(&table) == 0);

    /* Hearing the node again clears the misses and the down state. */
    assert(mesh_neighbour_observe(&table, 9, -85, 6, 3u * MESH_HELLO_INTERVAL_MS + 5));
    assert(mesh_neighbour_find(&table, 9)->missed == 0);
    assert(mesh_neighbour_live(&table) == 1);

    /* Table limit: 32 distinct nodes, then the longest-unheard slot is reused. */
    mesh_neighbour_init(&table);
    assert(mesh_neighbour_observe(&table, 1, -80, 0, 100));
    assert(mesh_neighbour_observe(&table, 1, -80, 0, 5000));
    for (uint16_t i = 2; i <= MESH_NEIGHBOUR_LIMIT; ++i)
        assert(mesh_neighbour_observe(&table, i, -80, 0, (uint32_t)i * 1000u + 6000u));
    assert(mesh_neighbour_live(&table) == MESH_NEIGHBOUR_LIMIT);
    assert(mesh_neighbour_observe(&table, 99, -70, 3, 999999));
    assert(mesh_neighbour_find(&table, 99) != NULL);
    assert(mesh_neighbour_find(&table, 1) == NULL); /* heard at t=5000, oldest; evicted when table fills */

    /* Documented signal table. */
    assert(mesh_signal_bars(-70) == 4);
    assert(mesh_signal_bars(-80) == 4);
    assert(mesh_signal_bars(-81) == 3);
    assert(mesh_signal_bars(-95) == 3);
    assert(mesh_signal_bars(-96) == 2);
    assert(mesh_signal_bars(-110) == 2);
    assert(mesh_signal_bars(-111) == 1);
    assert(mesh_signal_bars(-125) == 1);
    assert(mesh_signal_bars(-126) == 0);

    /* HELLO interval stays inside 10 % of five minutes. */
    for (uint32_t seed = 0; seed < 64; ++seed)
    {
        uint32_t delay = mesh_hello_delay_ms(seed * 2654435761u);
        assert(delay >= 270000u && delay <= 330000u);
    }
    assert(mesh_hello_delay_ms(0) == 270000u);

    /* HELLO payload: count then uint16 LE IDs. */
    uint16_t heard[3] = {12, 3456, 9999};
    uint8_t payload[MESH_HELLO_MAX_PAYLOAD];
    size_t length = mesh_hello_encode(heard, 3, payload, sizeof payload);
    assert(length == 7 && payload[0] == 3 && payload[1] == 12 && payload[2] == 0);
    assert(payload[3] == 3456u % 256u && payload[4] == 3456u / 256u);
    uint16_t decoded[MESH_HELLO_MAX_LISTED];
    size_t count = 0;
    assert(mesh_hello_decode(payload, length, decoded, MESH_HELLO_MAX_LISTED, &count));
    assert(count == 3 && decoded[0] == 12 && decoded[1] == 3456 && decoded[2] == 9999);

    /* An empty list is a valid beacon from a node that hears nobody yet. */
    length = mesh_hello_encode(NULL, 0, payload, sizeof payload);
    assert(length == 1 && payload[0] == 0);
    assert(mesh_hello_decode(payload, 1, decoded, MESH_HELLO_MAX_LISTED, &count) && count == 0);

    /* Rejections: wrong length, too many, too short. */
    uint8_t bad_len3[3] = {1, 0, 0};
    uint8_t bad_len1[1] = {1};
    assert(!mesh_hello_decode(bad_len3, 3, decoded, MESH_HELLO_MAX_LISTED, &count));
    assert(!mesh_hello_decode(bad_len1, 1, decoded, MESH_HELLO_MAX_LISTED, &count));
    uint8_t bad_too_many[MESH_HELLO_MAX_LISTED + 2];
    memset(bad_too_many, 0, sizeof bad_too_many);
    bad_too_many[0] = MESH_HELLO_MAX_LISTED + 1;
    assert(!mesh_hello_decode(bad_too_many, sizeof bad_too_many, decoded, MESH_HELLO_MAX_LISTED, &count));

    /* Nonzero node 0 is rejected in decode. */
    uint8_t bad_node0[2] = {0, 0};
    assert(!mesh_hello_decode(bad_node0, 2, decoded, MESH_HELLO_MAX_LISTED, &count));

    puts("neighbour: all checks passed");
    return 0;
}