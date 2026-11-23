#include "mesh_crypto.h"
#include "mesh_protocol.h"

#include <assert.h>
#include <string.h>

int main(void)
{
    uint8_t nonce[MESH_V3_NONCE_SIZE];
    mesh_v3_nonce(0x11223344u, 0x0102030405060708ULL, nonce);
    const uint8_t want_nonce[12] = {0x44, 0x33, 0x22, 0x11, 0x08, 0x07,
                                    0x06, 0x05, 0x04, 0x03, 0x02, 0x01};
    assert(memcmp(nonce, want_nonce, sizeof(nonce)) == 0);

    mesh_crypto_key_t key;
    memset(key.bytes, 0xA5, sizeof(key.bytes));
    mesh_v3_frame_t frame = {0};
    size_t payload_length = 0;
    assert(mesh_v3_payload_encode("Lloyd", "hello", frame.payload,
                                  sizeof(frame.payload), &payload_length));
    frame.type = MESH_TYPE_DATA;
    frame.flags = MESH_V3_FLAG_BROADCAST;
    frame.origin_node = 1;
    frame.origin_seq = 7;
    frame.origin_hop_limit = MESH_V3_MAX_HOP_LIMIT;
    frame.remaining_hops = MESH_V3_MAX_HOP_LIMIT;
    frame.tx_node = 42;
    frame.nonce_prefix = 0x11223344u;
    frame.nonce_counter = 9;
    frame.payload_length = (uint8_t)payload_length;

    uint8_t wire[MESH_V3_MAX_FRAME];
    size_t wire_length = 0;
    assert(mesh_v3_frame_serialize(&frame, wire, sizeof(wire), &wire_length));
    uint8_t plain[MESH_V3_MAX_PAYLOAD];
    memcpy(plain, frame.payload, payload_length);
    uint8_t sealed[MESH_V3_MAX_FRAME];
    memcpy(sealed, wire, wire_length);

    assert(mesh_crypto_frame_seal(&key, sealed, payload_length));
    assert(memcmp(&sealed[MESH_V3_OFF_PAYLOAD], plain, payload_length) != 0);
    assert(memcmp(&sealed[MESH_V3_OFF_PAYLOAD], wire, payload_length) != 0);

    uint8_t opened[MESH_V3_MAX_FRAME];
    memcpy(opened, sealed, wire_length);
    assert(mesh_crypto_frame_open(&key, opened, payload_length));
    assert(memcmp(&opened[MESH_V3_OFF_PAYLOAD], plain, payload_length) == 0);

    /* A tag is bound to the AAD, so changing a header byte must fail. */
    memcpy(opened, sealed, wire_length);
    opened[MESH_V3_OFF_REMAINING_HOPS] = 2;
    assert(!mesh_crypto_frame_open(&key, opened, payload_length));
    assert(opened[MESH_V3_OFF_PAYLOAD] == sealed[MESH_V3_OFF_PAYLOAD]);

    /* A different nonce must fail too. */
    memcpy(opened, sealed, wire_length);
    opened[MESH_V3_OFF_NONCE_COUNTER] ^= 1;
    assert(!mesh_crypto_frame_open(&key, opened, payload_length));

    memcpy(opened, sealed, wire_length);
    opened[MESH_V3_OFF_TAG(payload_length)] ^= 1;
    assert(!mesh_crypto_frame_open(&key, opened, payload_length));

    memcpy(opened, sealed, wire_length);
    opened[MESH_V3_OFF_PAYLOAD] ^= 1;
    assert(!mesh_crypto_frame_open(&key, opened, payload_length));

    mesh_crypto_key_t other_key = key;
    other_key.bytes[0] ^= 1;
    memcpy(opened, sealed, wire_length);
    assert(!mesh_crypto_frame_open(&other_key, opened, payload_length));

    /* The caller's length must match the frame's own length byte. */
    memcpy(opened, sealed, wire_length);
    assert(!mesh_crypto_frame_seal(&key, opened, 11));
    assert(!mesh_crypto_frame_open(&key, opened, 13));
    assert(!mesh_crypto_frame_seal(NULL, opened, 12));
    memcpy(opened, sealed, wire_length);
    opened[MESH_V3_OFF_PAYLOAD_LENGTH] = MESH_V3_MAX_PAYLOAD + 1;
    assert(!mesh_crypto_frame_seal(&key, opened, MESH_V3_MAX_PAYLOAD + 1));
    return 0;
}
