#ifndef MESH_CRYPTO_H
#define MESH_CRYPTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mesh_protocol.h"

#define MESH_CRYPTO_KEY_SIZE 32

typedef struct {
    uint8_t bytes[MESH_CRYPTO_KEY_SIZE];
} mesh_crypto_key_t;

/* AES-256-GCM backend. The firmware links mesh_crypto_psa.c (mbedtls PSA);
 * host tests link tests/host/mesh_crypto_double.c instead. `out` is ciphertext
 * followed by the 16-byte tag, so it needs length + MESH_V3_TAG_SIZE bytes. */
bool mesh_crypto_aead_seal(const mesh_crypto_key_t *key,
                           const uint8_t nonce[MESH_V3_NONCE_SIZE],
                           const uint8_t *aad, size_t aad_len,
                           const uint8_t *plaintext, size_t length,
                           uint8_t *out);
bool mesh_crypto_aead_open(const mesh_crypto_key_t *key,
                           const uint8_t nonce[MESH_V3_NONCE_SIZE],
                           const uint8_t *aad, size_t aad_len,
                           const uint8_t *ciphertext_and_tag, size_t length,
                           uint8_t *out_plaintext);

#define MESH_CRYPTO_ID_KEY_SIZE 32
#define MESH_CRYPTO_PUBKEY_SIZE 64
#define MESH_CRYPTO_SIG_SIZE 64

/* Per-node identity signature: ECDSA P-256 / SHA-256, raw r||s. The public key
 * is the uncompressed point without its 0x04 prefix. Host tests link the
 * stand-in in tests/host/mesh_crypto_double.c, which is not cryptography. */
bool mesh_crypto_identity_public(const uint8_t private_key[MESH_CRYPTO_ID_KEY_SIZE],
                                 uint8_t public_key[MESH_CRYPTO_PUBKEY_SIZE]);
bool mesh_crypto_identity_sign(const uint8_t private_key[MESH_CRYPTO_ID_KEY_SIZE],
                               const uint8_t *message, size_t length,
                               uint8_t signature[MESH_CRYPTO_SIG_SIZE]);
bool mesh_crypto_identity_verify(const uint8_t public_key[MESH_CRYPTO_PUBKEY_SIZE],
                                 const uint8_t *message, size_t length,
                                 const uint8_t signature[MESH_CRYPTO_SIG_SIZE]);

/* Static-static ECDH on the identity keys, then HKDF-SHA256 to a 32-byte AEAD
 * key. shortcut: no forward secrecy, a compromised identity key opens recorded
 * traffic; upgrade to ephemeral keys when the payload budget allows 64 more
 * bytes. */
bool mesh_crypto_ecdh(const uint8_t private_key[MESH_CRYPTO_ID_KEY_SIZE],
                      const uint8_t peer_public[MESH_CRYPTO_PUBKEY_SIZE],
                      uint8_t secret[MESH_CRYPTO_KEY_SIZE]);
bool mesh_crypto_kdf(const uint8_t secret[MESH_CRYPTO_KEY_SIZE], const char *info,
                     uint8_t out_key[MESH_CRYPTO_KEY_SIZE],
                     const uint8_t *salt, size_t salt_len);

/* First 4 bytes of SHA-256(key) as 8 lowercase hex characters, so two nodes
 * can be compared without revealing the key. `out` needs 9 bytes. */
bool mesh_crypto_key_fingerprint(const mesh_crypto_key_t *key, char out[9]);

/* C.1 frame seal/open, in place. AAD is header bytes 0..31 and the nonce comes
 * from the frame's own nonce fields, so a relay must set nonce_prefix and
 * nonce_counter before sealing. A failed open leaves the frame unchanged. */
bool mesh_crypto_frame_seal(const mesh_crypto_key_t *key, uint8_t *frame,
                            size_t payload_length);
bool mesh_crypto_frame_open(const mesh_crypto_key_t *key, uint8_t *frame,
                            size_t payload_length);

#endif
