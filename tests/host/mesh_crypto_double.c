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

/* Identity signatures are stubbed the same way: a deterministic FNV-mixed
 * 64-byte value, so the suite exercises framing, pinning and tamper rejection.
 * The real ECDSA path only runs on target. */
static void identity_stream(uint64_t hash, uint8_t *out, size_t length)
{
    for (size_t i = 0; i < length; ++i)
    {
        hash = hash * 6364136223846793005ULL + 1442695040888963407ULL;
        out[i] = (uint8_t)(hash >> 40);
    }
}

bool mesh_crypto_identity_public(const uint8_t private_key[MESH_CRYPTO_ID_KEY_SIZE],
                                 uint8_t public_key[MESH_CRYPTO_PUBKEY_SIZE])
{
    if (!private_key || !public_key) return false;
    identity_stream(mix(0xCBF29CE484222325ULL, private_key, MESH_CRYPTO_ID_KEY_SIZE),
                    public_key, MESH_CRYPTO_PUBKEY_SIZE);
    return true;
}

bool mesh_crypto_identity_sign(const uint8_t private_key[MESH_CRYPTO_ID_KEY_SIZE],
                               const uint8_t *message, size_t length,
                               uint8_t signature[MESH_CRYPTO_SIG_SIZE])
{
    uint8_t public_key[MESH_CRYPTO_PUBKEY_SIZE];
    if (!private_key || !signature || (!message && length) ||
        !mesh_crypto_identity_public(private_key, public_key)) return false;
    identity_stream(mix(mix(0xCBF29CE484222325ULL, public_key, MESH_CRYPTO_PUBKEY_SIZE),
                        message, length), signature, MESH_CRYPTO_SIG_SIZE);
    return true;
}

bool mesh_crypto_identity_verify(const uint8_t public_key[MESH_CRYPTO_PUBKEY_SIZE],
                                 const uint8_t *message, size_t length,
                                 const uint8_t signature[MESH_CRYPTO_SIG_SIZE])
{
    uint8_t expected[MESH_CRYPTO_SIG_SIZE];
    if (!public_key || !signature || (!message && length)) return false;
    identity_stream(mix(mix(0xCBF29CE484222325ULL, public_key, MESH_CRYPTO_PUBKEY_SIZE),
                        message, length), expected, MESH_CRYPTO_SIG_SIZE);
    uint8_t diff = 0;
    for (unsigned i = 0; i < MESH_CRYPTO_SIG_SIZE; ++i) diff |= (uint8_t)(expected[i] ^ signature[i]);
    return diff == 0;
}

/* ECDH stand-in: mixing both public keys in a fixed order is symmetric, which
 * is all the suite needs to see the two sides agree. */
bool mesh_crypto_ecdh(const uint8_t private_key[MESH_CRYPTO_ID_KEY_SIZE],
                      const uint8_t peer_public[MESH_CRYPTO_PUBKEY_SIZE],
                      uint8_t secret[MESH_CRYPTO_KEY_SIZE])
{
    uint8_t own[MESH_CRYPTO_PUBKEY_SIZE];
    if (!private_key || !peer_public || !secret ||
        !mesh_crypto_identity_public(private_key, own)) return false;
    const uint8_t *first = own, *second = peer_public;
    if (memcmp(own, peer_public, MESH_CRYPTO_PUBKEY_SIZE) > 0)
    {
        first = peer_public;
        second = own;
    }
    uint64_t hash = mix(mix(0xCBF29CE484222325ULL, first, MESH_CRYPTO_PUBKEY_SIZE),
                        second, MESH_CRYPTO_PUBKEY_SIZE);
    identity_stream(hash, secret, MESH_CRYPTO_KEY_SIZE);
    return true;
}

bool mesh_crypto_kdf(const uint8_t secret[MESH_CRYPTO_KEY_SIZE], const char *info,
                     uint8_t out_key[MESH_CRYPTO_KEY_SIZE],
                     const uint8_t *salt, size_t salt_len)
{
    if (!secret || !info || !out_key) return false;
    identity_stream(mix(0xCBF29CE484222325ULL, secret, MESH_CRYPTO_KEY_SIZE),
                    out_key, MESH_CRYPTO_KEY_SIZE);
    size_t n = strlen(info);
    for (size_t i = 0; i < MESH_CRYPTO_KEY_SIZE; ++i)
        out_key[i] ^= (uint8_t)(info[i % (n ? n : 1)]);
    /* Incorporate optional salt: XOR each byte with salt byte (cycling) */
    if (salt && salt_len > 0) {
        for (size_t i = 0; i < MESH_CRYPTO_KEY_SIZE; ++i)
            out_key[i] ^= salt[i % salt_len];
    }
    return true;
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
