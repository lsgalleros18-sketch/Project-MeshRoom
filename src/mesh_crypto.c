#include "mesh_crypto.h"

#include <string.h>

_Static_assert(MESH_CRYPTO_KEY_SIZE == 32, "C.1 uses AES-256");
_Static_assert(MESH_V3_NONCE_SIZE == 12, "GCM takes a 12-byte nonce");

static uint32_t read_le32(const uint8_t *in)
{
    uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i) value |= (uint32_t)in[i] << (8 * i);
    return value;
}

static uint64_t read_le64(const uint8_t *in)
{
    uint64_t value = 0;
    for (unsigned i = 0; i < 8; ++i) value |= (uint64_t)in[i] << (8 * i);
    return value;
}

/* Only a frame the codec just serialised is sealed, so the length byte must
 * agree with the caller's length. */
static bool frame_ok(const mesh_crypto_key_t *key, const uint8_t *frame,
                     size_t payload_length)
{
    return key != NULL && frame != NULL && payload_length <= MESH_V3_MAX_PAYLOAD &&
           frame[MESH_V3_OFF_PAYLOAD_LENGTH] == payload_length;
}

bool mesh_crypto_frame_seal(const mesh_crypto_key_t *key, uint8_t *frame,
                            size_t payload_length)
{
    if (!frame_ok(key, frame, payload_length)) return false;
    uint8_t nonce[MESH_V3_NONCE_SIZE];
    uint8_t sealed[MESH_V3_MAX_PAYLOAD + MESH_V3_TAG_SIZE];
    mesh_v3_nonce(read_le32(&frame[MESH_V3_OFF_NONCE_PREFIX]),
                  read_le64(&frame[MESH_V3_OFF_NONCE_COUNTER]), nonce);
    if (!mesh_crypto_aead_seal(key, nonce, frame, MESH_V3_HEADER_SIZE,
                               &frame[MESH_V3_OFF_PAYLOAD], payload_length, sealed))
        return false;
    memcpy(&frame[MESH_V3_OFF_PAYLOAD], sealed, payload_length + MESH_V3_TAG_SIZE);
    return true;
}

bool mesh_crypto_frame_open(const mesh_crypto_key_t *key, uint8_t *frame,
                            size_t payload_length)
{
    if (!frame_ok(key, frame, payload_length)) return false;
    uint8_t nonce[MESH_V3_NONCE_SIZE];
    uint8_t opened[MESH_V3_MAX_PAYLOAD];
    mesh_v3_nonce(read_le32(&frame[MESH_V3_OFF_NONCE_PREFIX]),
                  read_le64(&frame[MESH_V3_OFF_NONCE_COUNTER]), nonce);
    bool ok = mesh_crypto_aead_open(key, nonce, frame, MESH_V3_HEADER_SIZE,
                                    &frame[MESH_V3_OFF_PAYLOAD], payload_length,
                                    opened);
    if (ok) memcpy(&frame[MESH_V3_OFF_PAYLOAD], opened, payload_length);
    memset(opened, 0, sizeof(opened));
    return ok;
}
