/* Host stand-in for src/mesh_crypto_psa.c. It is NOT cryptography: a
 * reversible XOR stream plus a 16-byte FNV tag, just enough for the host suite
 * to exercise nonce construction, AAD coverage, the tag slot and tamper
 * rejection. Never link this into firmware. */
#include "mesh_crypto.h"

#include <string.h>

static uint64_t mix(uint64_t hash, const uint8_t *data, size_t length)
{
    for (size_t i = 0; i < length; ++i)
    {
        hash ^= data[i];
        hash *= 0x00000100000001B3ULL;
    }
    return hash;
}

static uint64_t stream_head(const mesh_crypto_key_t *key,
                            const uint8_t nonce[MESH_V3_NONCE_SIZE],
                            const uint8_t *aad, size_t aad_len)
{
    uint64_t hash = 0xCBF29CE484222325ULL;
    hash = mix(hash, key->bytes, MESH_CRYPTO_KEY_SIZE);
    hash = mix(hash, nonce, MESH_V3_NONCE_SIZE);
    return mix(hash, aad, aad_len);
}

static void write_tag(uint64_t hash, const uint8_t *data, size_t length, uint8_t *out)
{
    hash = mix(hash, data, length);
    for (unsigned i = 0; i < MESH_V3_TAG_SIZE; ++i)
    {
        hash = hash * 6364136223846793005ULL + 1442695040888963407ULL;
        out[i] = (uint8_t)(hash >> 40);
    }
}

bool mesh_crypto_aead_seal(const mesh_crypto_key_t *key,
                           const uint8_t nonce[MESH_V3_NONCE_SIZE],
                           const uint8_t *aad, size_t aad_len,
                           const uint8_t *plaintext, size_t length,
                           uint8_t *out)
{
    if (!key || !nonce || !out || (!aad && aad_len) || (!plaintext && length))
        return false;
    uint64_t stream = stream_head(key, nonce, aad, aad_len);
    for (size_t i = 0; i < length; ++i)
    {
        stream = stream * 6364136223846793005ULL + 1442695040888963407ULL;
        out[i] = plaintext[i] ^ (uint8_t)(stream >> 33);
    }
    write_tag(stream_head(key, nonce, aad, aad_len), out, length, out + length);
    return true;
}

bool mesh_crypto_aead_open(const mesh_crypto_key_t *key,
                           const uint8_t nonce[MESH_V3_NONCE_SIZE],
                           const uint8_t *aad, size_t aad_len,
                           const uint8_t *ciphertext_and_tag, size_t length,
                           uint8_t *out_plaintext)
{
    if (!key || !nonce || !ciphertext_and_tag || !out_plaintext ||
        (!aad && aad_len))
        return false;
    uint64_t base = stream_head(key, nonce, aad, aad_len);
    uint8_t expected[MESH_V3_TAG_SIZE];
    write_tag(base, ciphertext_and_tag, length, expected);
    uint8_t diff = 0;
    for (unsigned i = 0; i < MESH_V3_TAG_SIZE; ++i)
        diff |= (uint8_t)(expected[i] ^ ciphertext_and_tag[length + i]);
    if (diff) return false;
    uint64_t stream = base;
    for (size_t i = 0; i < length; ++i)
    {
        stream = stream * 6364136223846793005ULL + 1442695040888963407ULL;
        out_plaintext[i] = ciphertext_and_tag[i] ^ (uint8_t)(stream >> 33);
    }
    return true;
}
