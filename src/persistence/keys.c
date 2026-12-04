#include "persistence/keys.h"

#include <stdio.h>
#include <string.h>

#include "app_state.h"
#include "esp_random.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mesh_web.h"
#include "nvs.h"

/* shortcut: one build-time shared key until provisioning exists (Phase 3),
 * replaced by key material entered once by the operator. */
static const uint8_t s_dev_key[MESH_CRYPTO_KEY_SIZE] = {
    0x4d,0x65,0x73,0x68,0x52,0x6f,0x6f,0x6d,0x20,0x64,0x65,0x76,0x20,0x6b,0x65,0x79,
    0x20,0x6e,0x6f,0x74,0x20,0x61,0x20,0x73,0x65,0x63,0x72,0x65,0x74,0x21,0x21,0x21
};

/* This node's signing key. shortcut: stored in plaintext NVS, the same
 * protection the shared mesh key already has; wrap it once NVS encryption or
 * per-node provisioning exists. */
static uint8_t s_id_priv[MESH_CRYPTO_ID_KEY_SIZE], s_id_pub[MESH_CRYPTO_PUBKEY_SIZE];
static bool s_id_ready;

void keys_load(void)
{
    nvs_handle_t h;
    bool stored = false;
    if (nvs_open("meshroom", NVS_READWRITE, &h) == ESP_OK) {
        size_t length = sizeof s_key.bytes;
        stored = nvs_get_blob(h, "mesh_key", s_key.bytes, &length) == ESP_OK &&
                 length == sizeof s_key.bytes;
        nvs_close(h);
    }
    /* The prefix is derived, not stored: a random one per node can collide and
     * nothing could check it. */
    s_nonce_prefix = mesh_nonce_prefix(s_self_node);
    if (!stored) {
        memcpy(s_key.bytes, s_dev_key, sizeof s_dev_key);
        printf("[CRYPTO] No stored key; using the build-time development key.\n");
    } else {
        printf("[CRYPTO] Using stored key\n");
    }
    /* Fingerprint the key actually in use, not the empty buffer read above. */
    char fingerprint[9];
    if (mesh_crypto_key_fingerprint(&s_key, fingerprint)) {
        printf("[CRYPTO] Key fingerprint %s%s\n", fingerprint,
               stored ? "" : " (development key)");
        mesh_web_set_key_fingerprint(fingerprint);
    } else {
        printf("[CRYPTO] Key fingerprint unavailable\n");
    }
    printf("[CRYPTO] Nonce prefix %08x (derived from node id)\n", (unsigned)s_nonce_prefix);
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool key_from_hex(const char *hex, mesh_crypto_key_t *out)
{
    if (!hex || !out || strlen(hex) != MESH_CRYPTO_KEY_SIZE * 2) return false;
    for (size_t i = 0; i < MESH_CRYPTO_KEY_SIZE; ++i) {
        int hi = hex_nibble(hex[i * 2]);
        int lo = hex_nibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        out->bytes[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

/* Stores the key and reboots so no task ever seals with a half-written key.
 * The key itself never reaches the console: only its fingerprint does, which is
 * enough to tell whether every node holds the same one. */
bool keys_store_and_restart(const mesh_crypto_key_t *key)
{
    nvs_handle_t h;
    if (nvs_open("meshroom", NVS_READWRITE, &h) != ESP_OK) return false;
    bool ok = nvs_set_blob(h, "mesh_key", key->bytes, sizeof key->bytes) == ESP_OK &&
              nvs_commit(h) == ESP_OK;
    nvs_close(h);
    if (!ok) return false;
    char fingerprint[9] = "????????";
    (void)mesh_crypto_key_fingerprint(key, fingerprint);
    printf("[CRYPTO] Stored key %s; restarting to apply.\n", fingerprint);
    vTaskDelay(pdMS_TO_TICKS(100)); /* let the line flush before the reboot */
    esp_restart();
    return true;
}

void identity_key_load(void)
{
    nvs_handle_t h = 0;
    size_t n = sizeof s_id_priv;
    bool stored = false;
    if (nvs_open("meshroom", NVS_READWRITE, &h) == ESP_OK) {
        stored = nvs_get_blob(h, "id_priv", s_id_priv, &n) == ESP_OK && n == sizeof s_id_priv;
        if (!stored) {
            for (size_t i = 0; i < sizeof s_id_priv; i += 4) {
                uint32_t random = esp_random();
                memcpy(s_id_priv + i, &random, 4);
            }
            stored = nvs_set_blob(h, "id_priv", s_id_priv, sizeof s_id_priv) == ESP_OK &&
                     nvs_commit(h) == ESP_OK;
        }
        nvs_close(h);
    }

    s_id_ready = stored && mesh_crypto_identity_public(s_id_priv, s_id_pub);
    if (!s_id_ready) {
        printf("[IDENTITY] Signing key unavailable; records stay unsigned and are not addressable.\n");
        return;
    }
    mesh_crypto_key_t head = { 0 };
    memcpy(head.bytes, s_id_pub, sizeof head.bytes);
    char fingerprint[9] = "????????";
    (void)mesh_crypto_key_fingerprint(&head, fingerprint);
    printf("[IDENTITY] Signing key %s%s\n", fingerprint, stored ? "" : " (newly generated)");
}

bool identity_ready(void) { return s_id_ready; }

bool identity_pub(uint8_t out[MESH_CRYPTO_PUBKEY_SIZE])
{
    if (!s_id_ready) return false;
    memcpy(out, s_id_pub, MESH_CRYPTO_PUBKEY_SIZE);
    return true;
}

bool identity_sign(const uint8_t *message, size_t length,
                   uint8_t out[MESH_CRYPTO_SIG_SIZE])
{
    return s_id_ready && mesh_crypto_identity_sign(s_id_priv, message, length, out);
}

bool identity_ecdh(const uint8_t peer[MESH_CRYPTO_PUBKEY_SIZE],
                   uint8_t secret[MESH_CRYPTO_KEY_SIZE])
{
    return s_id_ready && mesh_crypto_ecdh(s_id_priv, peer, secret);
}

void identity_fingerprint(char out[9])
{
    memcpy(out, "????????", 9);
    if (!s_id_ready) return;
    mesh_crypto_key_t head = { 0 };
    memcpy(head.bytes, s_id_pub, sizeof head.bytes);
    (void)mesh_crypto_key_fingerprint(&head, out);
}

bool pin_read(uint16_t node, uint8_t out[MESH_CRYPTO_PUBKEY_SIZE])
{
    nvs_handle_t h = 0;
    if (nvs_open("meshroom", NVS_READONLY, &h) != ESP_OK) return false;
    char key[12]; snprintf(key, sizeof key, "pk%u", (unsigned)node);
    size_t n = MESH_CRYPTO_PUBKEY_SIZE;
    bool ok = nvs_get_blob(h, key, out, &n) == ESP_OK && n == MESH_CRYPTO_PUBKEY_SIZE;
    nvs_close(h);
    return ok;
}

bool pin_write(uint16_t node, const uint8_t pub[MESH_CRYPTO_PUBKEY_SIZE])
{
    nvs_handle_t h = 0;
    if (nvs_open("meshroom", NVS_READWRITE, &h) != ESP_OK) return false;
    char key[12]; snprintf(key, sizeof key, "pk%u", (unsigned)node);
    bool ok = nvs_set_blob(h, key, pub, MESH_CRYPTO_PUBKEY_SIZE) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

bool pin_forget(uint16_t node)
{
    nvs_handle_t h = 0;
    if (nvs_open("meshroom", NVS_READWRITE, &h) != ESP_OK) return false;
    char key[12]; snprintf(key, sizeof key, "pk%u", (unsigned)node);
    esp_err_t e = nvs_erase_key(h, key);
    (void)nvs_commit(h);
    nvs_close(h);
    return e == ESP_OK;
}
