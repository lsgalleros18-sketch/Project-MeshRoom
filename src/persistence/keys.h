#ifndef KEYS_H
#define KEYS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "mesh_crypto.h"

/* False when no key is stored; the caller must then keep the radio off. */
bool keys_load(void);
bool key_from_hex(const char *hex, mesh_crypto_key_t *out);
/* Stores the key and reboots so no task ever seals with a half-written key. */
bool keys_store_and_restart(const mesh_crypto_key_t *key);

void identity_key_load(void);
/* The signing key never leaves this module; callers get an operation, not bytes. */
bool identity_ready(void);
bool identity_pub(uint8_t out[MESH_CRYPTO_PUBKEY_SIZE]);
bool identity_sign(const uint8_t *message, size_t length,
                   uint8_t out[MESH_CRYPTO_SIG_SIZE]);
bool identity_ecdh(const uint8_t peer[MESH_CRYPTO_PUBKEY_SIZE],
                   uint8_t secret[MESH_CRYPTO_KEY_SIZE]);
void identity_fingerprint(char out[9]);
void pubkey_fingerprint(const uint8_t pub[MESH_CRYPTO_PUBKEY_SIZE], char out[9]);

/* Peers pin the first key they see per node. pin_read returns ESP_OK with a
 * stored key, ESP_ERR_NVS_NOT_FOUND when none is pinned, and any other error
 * for a failed read; the caller may pin only on NOT_FOUND. */
esp_err_t pin_read(uint16_t node, uint8_t out[MESH_CRYPTO_PUBKEY_SIZE]);
bool pin_write(uint16_t node, const uint8_t pub[MESH_CRYPTO_PUBKEY_SIZE]);
bool pin_forget(uint16_t node);
/* Prints each pinned node and its key fingerprint for an in-person check. */
void pin_list(void);

#endif
