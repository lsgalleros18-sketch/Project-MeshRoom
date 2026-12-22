#include "mesh_crypto.h"

#include "psa/crypto.h"
#include <stdio.h>
#include <string.h>

/* The key is imported per call: at LoRa rates that cost is irrelevant.
 * shortcut: no cached key id, cache one if sustained throughput ever matters. */
static bool import_key(const mesh_crypto_key_t *key, mbedtls_svc_key_id_t *out)
{
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_ENCRYPT | PSA_KEY_USAGE_DECRYPT);
    psa_set_key_algorithm(&attributes, PSA_ALG_GCM);
    psa_set_key_type(&attributes, PSA_KEY_TYPE_AES);
    psa_set_key_bits(&attributes, 8 * MESH_CRYPTO_KEY_SIZE);
    return psa_import_key(&attributes, key->bytes, MESH_CRYPTO_KEY_SIZE, out) ==
           PSA_SUCCESS;
}

static bool crypto_ready(void)
{
    static bool tried;
    static bool ready;
    if (!tried)
    {
        tried = true;
        ready = psa_crypto_init() == PSA_SUCCESS;
    }
    return ready;
}

static bool identity_key(const uint8_t private_key[MESH_CRYPTO_ID_KEY_SIZE],
                         psa_key_usage_t usage, mbedtls_svc_key_id_t *out)
{
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_usage_flags(&attributes, usage);
    psa_set_key_algorithm(&attributes, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
    psa_set_key_type(&attributes, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attributes, 256);
    return psa_import_key(&attributes, private_key, MESH_CRYPTO_ID_KEY_SIZE, out) ==
           PSA_SUCCESS;
}

/* ECDSA signs a digest; hashing here keeps the call inside PSA instead of
 * relying on psa_sign_message being compiled in. */
static bool sha256(const uint8_t *message, size_t length, uint8_t digest[32])
{
    size_t produced = 0;
    return crypto_ready() &&
           psa_hash_compute(PSA_ALG_SHA_256, message, length, digest, 32, &produced) ==
               PSA_SUCCESS &&
           produced == 32;
}

bool mesh_crypto_identity_public(const uint8_t private_key[MESH_CRYPTO_ID_KEY_SIZE],
                                 uint8_t public_key[MESH_CRYPTO_PUBKEY_SIZE])
{
    if (!private_key || !public_key || !crypto_ready()) return false;
    mbedtls_svc_key_id_t key;
    if (!identity_key(private_key, PSA_KEY_USAGE_EXPORT, &key)) return false;
    uint8_t raw[MESH_CRYPTO_PUBKEY_SIZE + 1];
    size_t produced = 0;
    psa_status_t status = psa_export_public_key(key, raw, sizeof raw, &produced);
    (void)psa_destroy_key(key);
    if (status != PSA_SUCCESS || produced != sizeof raw || raw[0] != 0x04) return false;
    memcpy(public_key, raw + 1, MESH_CRYPTO_PUBKEY_SIZE);
    return true;
}

bool mesh_crypto_identity_sign(const uint8_t private_key[MESH_CRYPTO_ID_KEY_SIZE],
                               const uint8_t *message, size_t length,
                               uint8_t signature[MESH_CRYPTO_SIG_SIZE])
{
    uint8_t digest[32];
    if (!private_key || !signature || (!message && length) ||
        !sha256(message, length, digest)) return false;
    mbedtls_svc_key_id_t key;
    if (!identity_key(private_key, PSA_KEY_USAGE_SIGN_HASH, &key)) return false;
    size_t produced = 0;
    psa_status_t status = psa_sign_hash(key, PSA_ALG_ECDSA(PSA_ALG_SHA_256), digest,
                                        sizeof digest, signature, MESH_CRYPTO_SIG_SIZE,
                                        &produced);
    (void)psa_destroy_key(key);
    /* mbedtls emits the raw r||s form PSA specifies; anything else is refused
     * rather than shipped as a record no peer can read. */
    return status == PSA_SUCCESS && produced == MESH_CRYPTO_SIG_SIZE;
}

bool mesh_crypto_identity_verify(const uint8_t public_key[MESH_CRYPTO_PUBKEY_SIZE],
                                 const uint8_t *message, size_t length,
                                 const uint8_t signature[MESH_CRYPTO_SIG_SIZE])
{
    uint8_t digest[32], raw[MESH_CRYPTO_PUBKEY_SIZE + 1];
    if (!public_key || !signature || (!message && length) ||
        !sha256(message, length, digest)) return false;
    raw[0] = 0x04;
    memcpy(raw + 1, public_key, MESH_CRYPTO_PUBKEY_SIZE);
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_VERIFY_HASH);
    psa_set_key_algorithm(&attributes, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
    psa_set_key_type(&attributes, PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attributes, 256);
    mbedtls_svc_key_id_t key;
    if (psa_import_key(&attributes, raw, sizeof raw, &key) != PSA_SUCCESS) return false;
    psa_status_t status = psa_verify_hash(key, PSA_ALG_ECDSA(PSA_ALG_SHA_256), digest,
                                          sizeof digest, signature,
                                          MESH_CRYPTO_SIG_SIZE);
    (void)psa_destroy_key(key);
    return status == PSA_SUCCESS;
}

bool mesh_crypto_ecdh(const uint8_t private_key[MESH_CRYPTO_ID_KEY_SIZE],
                      const uint8_t peer_public[MESH_CRYPTO_PUBKEY_SIZE],
                      uint8_t secret[MESH_CRYPTO_KEY_SIZE])
{
    if (!private_key || !peer_public || !secret || !crypto_ready()) return false;
    uint8_t raw[MESH_CRYPTO_PUBKEY_SIZE + 1];
    raw[0] = 0x04;
    memcpy(raw + 1, peer_public, MESH_CRYPTO_PUBKEY_SIZE);
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_DERIVE);
    psa_set_key_algorithm(&attributes, PSA_ALG_ECDH);
    psa_set_key_type(&attributes, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attributes, 256);
    mbedtls_svc_key_id_t key;
    if (psa_import_key(&attributes, private_key, MESH_CRYPTO_ID_KEY_SIZE, &key) != PSA_SUCCESS)
        return false;
    size_t produced = 0;
    psa_status_t status = psa_raw_key_agreement(PSA_ALG_ECDH, key, raw, sizeof raw,
                                                secret, MESH_CRYPTO_KEY_SIZE, &produced);
    (void)psa_destroy_key(key);
    return status == PSA_SUCCESS && produced == MESH_CRYPTO_KEY_SIZE;
}

bool mesh_crypto_kdf(const uint8_t secret[MESH_CRYPTO_KEY_SIZE], const char *info,
                     uint8_t out_key[MESH_CRYPTO_KEY_SIZE],
                     const uint8_t *salt, size_t salt_len)
{
    if (!secret || !info || !out_key || !crypto_ready()) return false;
    psa_key_derivation_operation_t op = PSA_KEY_DERIVATION_OPERATION_INIT;
    /* Use the additional account salt if provided, otherwise fall back to the
     * fixed identity-domain salt so old sealed DMs still open. */
    const uint8_t *kdf_salt = (salt && salt_len > 0) ? salt : (const uint8_t *)MESH_IDENTITY_DOMAIN;
    size_t kdf_salt_len = (salt && salt_len > 0) ? salt_len : strlen(MESH_IDENTITY_DOMAIN);
    psa_status_t status = psa_key_derivation_setup(&op, PSA_ALG_HKDF(PSA_ALG_SHA_256));
    if (status == PSA_SUCCESS) status = psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_SALT, kdf_salt, kdf_salt_len);
    if (status == PSA_SUCCESS) status = psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_INFO, (const uint8_t *)info, strlen(info));
    if (status == PSA_SUCCESS) status = psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_SECRET, secret, MESH_CRYPTO_KEY_SIZE);
    if (status == PSA_SUCCESS) status = psa_key_derivation_output_bytes(&op, out_key, MESH_CRYPTO_KEY_SIZE);
    (void)psa_key_derivation_abort(&op);
    return status == PSA_SUCCESS;
}

bool mesh_crypto_key_fingerprint(const mesh_crypto_key_t *key, char out[9])
{
    uint8_t digest[32];
    size_t length = 0;
    if (!key || !out || !crypto_ready()) return false;
    if (psa_hash_compute(PSA_ALG_SHA_256, key->bytes, MESH_CRYPTO_KEY_SIZE, digest,
                         sizeof digest, &length) != PSA_SUCCESS ||
        length != sizeof digest)
        return false;
    snprintf(out, 9, "%02x%02x%02x%02x", digest[0], digest[1], digest[2], digest[3]);
    return true;
}

bool mesh_crypto_aead_seal(const mesh_crypto_key_t *key,
                           const uint8_t nonce[MESH_V3_NONCE_SIZE],
                           const uint8_t *aad, size_t aad_len,
                           const uint8_t *plaintext, size_t length,
                           uint8_t *out)
{
    if (!key || !nonce || (!aad && aad_len) || (!plaintext && length) || !out)
        return false;
    if (!crypto_ready()) return false;
    mbedtls_svc_key_id_t key_id;
    if (!import_key(key, &key_id)) return false;
    size_t produced = 0;
    psa_status_t status = psa_aead_encrypt(key_id, PSA_ALG_GCM, nonce,
                                           MESH_V3_NONCE_SIZE, aad, aad_len,
                                           plaintext, length, out,
                                           length + MESH_V3_TAG_SIZE, &produced);
    (void)psa_destroy_key(key_id);
    return status == PSA_SUCCESS && produced == length + MESH_V3_TAG_SIZE;
}

bool mesh_crypto_aead_open(const mesh_crypto_key_t *key,
                           const uint8_t nonce[MESH_V3_NONCE_SIZE],
                           const uint8_t *aad, size_t aad_len,
                           const uint8_t *ciphertext_and_tag, size_t length,
                           uint8_t *out_plaintext)
{
    if (!key || !nonce || (!aad && aad_len) || (!ciphertext_and_tag && length) ||
        !out_plaintext)
        return false;
    if (!crypto_ready()) return false;
    mbedtls_svc_key_id_t key_id;
    if (!import_key(key, &key_id)) return false;
    size_t produced = 0;
    psa_status_t status = psa_aead_decrypt(key_id, PSA_ALG_GCM, nonce,
                                           MESH_V3_NONCE_SIZE, aad, aad_len,
                                           ciphertext_and_tag,
                                           length + MESH_V3_TAG_SIZE,
                                           out_plaintext, length, &produced);
    (void)psa_destroy_key(key_id);
    return status == PSA_SUCCESS && produced == length;
}
