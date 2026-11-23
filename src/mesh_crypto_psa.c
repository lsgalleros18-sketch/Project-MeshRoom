#include "mesh_crypto.h"

#include "psa/crypto.h"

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
