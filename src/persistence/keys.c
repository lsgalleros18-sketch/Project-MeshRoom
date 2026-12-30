#include "persistence/keys.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_state.h"
#include "esp_random.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mesh_web.h"
#include "nvs.h"

/* This node's signing key. shortcut: stored in plaintext NVS, the same
 * protection the shared mesh key already has; wrap it once NVS encryption or
 * per-node provisioning exists. */
static uint8_t s_id_priv[MESH_CRYPTO_ID_KEY_SIZE], s_id_pub[MESH_CRYPTO_PUBKEY_SIZE];
static bool s_id_ready;

/* False when no key is stored: the radio must then stay off, because a shared
 * build-time key is not a secret and any copy of the firmware could read every
 * frame on the air. */
bool keys_load(void)
{
    nvs_handle_t h;
    bool stored = false;
    if (nvs_open("meshroom", NVS_READWRITE, &h) == ESP_OK) {
        size_t length = sizeof s_key.bytes;
        stored = nvs_get_blob(h, "mesh_key", s_key.bytes, &length) == ESP_OK &&
                 length == sizeof s_key.bytes;
        nvs_close(h);
    }
    if (!stored) {
        printf("[CRYPTO] No stored key; radio stays off.\n");
        return false;
    }
    printf("[CRYPTO] Using stored key\n");
    char fingerprint[9];
    if (mesh_crypto_key_fingerprint(&s_key, fingerprint)) {
        printf("[CRYPTO] Key fingerprint %s\n", fingerprint);
        mesh_web_set_key_fingerprint(fingerprint);
    } else {
        printf("[CRYPTO] Key fingerprint unavailable\n");
    }
    return true;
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
    bool stored = false, generated = false;
    if (nvs_open("meshroom", NVS_READWRITE, &h) == ESP_OK) {
        esp_err_t e = nvs_get_blob(h, "id_priv", s_id_priv, &n);
        if (e == ESP_OK && n == sizeof s_id_priv) {
            stored = true;
        } else if (e == ESP_ERR_NVS_NOT_FOUND) {
            /* Only a missing key creates one; a read error must not replace
             * it and break every peer pin. */
            for (size_t i = 0; i < sizeof s_id_priv; i += 4) {
                uint32_t random = esp_random();
                memcpy(s_id_priv + i, &random, 4);
            }
            stored = nvs_set_blob(h, "id_priv", s_id_priv, sizeof s_id_priv) == ESP_OK &&
                     nvs_commit(h) == ESP_OK;
            generated = stored;
        }
        nvs_close(h);
    }

    s_id_ready = stored && mesh_crypto_identity_public(s_id_priv, s_id_pub);
    if (!s_id_ready) {
        printf("[IDENTITY] Signing key unavailable; records stay unsigned and are not addressable.\n");
        return;
    }
    char fingerprint[9];
    pubkey_fingerprint(s_id_pub, fingerprint);
    printf("[IDENTITY] Signing key %s%s\n", fingerprint, generated ? " (newly generated)" : "");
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

void pubkey_fingerprint(const uint8_t pub[MESH_CRYPTO_PUBKEY_SIZE], char out[9])
{
    memcpy(out, "????????", 9);
    if (!pub) return;
    mesh_crypto_key_t head = { 0 };
    memcpy(head.bytes, pub, sizeof head.bytes);
    (void)mesh_crypto_key_fingerprint(&head, out);
}

void identity_fingerprint(char out[9])
{
    if (s_id_ready) pubkey_fingerprint(s_id_pub, out);
    else memcpy(out, "????????", 9);
}

esp_err_t pin_read(uint16_t node, uint8_t out[MESH_CRYPTO_PUBKEY_SIZE])
{
    nvs_handle_t h = 0;
    esp_err_t e = nvs_open("meshroom", NVS_READONLY, &h);
    if (e != ESP_OK) return e;
    char key[12]; snprintf(key, sizeof key, "pk%u", (unsigned)node);
    size_t n = MESH_CRYPTO_PUBKEY_SIZE;
    e = nvs_get_blob(h, key, out, &n);
    nvs_close(h);
    if (e != ESP_OK) return e;
    return n == MESH_CRYPTO_PUBKEY_SIZE ? ESP_OK : ESP_ERR_INVALID_SIZE;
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
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
    return e == ESP_OK;
}

void pin_list(void)
{
    nvs_iterator_t it = NULL;
    unsigned count = 0;
    esp_err_t e = nvs_entry_find("nvs", "meshroom", NVS_TYPE_BLOB, &it);
    while (e == ESP_OK) {
        nvs_entry_info_t info;
        if (nvs_entry_info(it, &info) == ESP_OK && strncmp(info.key, "pk", 2) == 0) {
            char *end = NULL;
            unsigned long node = strtoul(info.key + 2, &end, 10);
            if (end && *end == '\0' && node >= 1 && node <= 9999) {
                uint8_t pub[MESH_CRYPTO_PUBKEY_SIZE];
                char fingerprint[9];
                if (pin_read((uint16_t)node, pub) == ESP_OK) {
                    pubkey_fingerprint(pub, fingerprint);
                    printf("[IDENTITY] Pinned node %u key %s\n", (unsigned)node, fingerprint);
                    ++count;
                }
            }
        }
        e = nvs_entry_next(&it);
    }
    if (it) nvs_release_iterator(it);
    if (!count) printf("[IDENTITY] No pinned node keys.\n");
}
