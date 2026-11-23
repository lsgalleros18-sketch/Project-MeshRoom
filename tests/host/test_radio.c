#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "mesh_radio.h"

static uint8_t s_sent[16];
static size_t s_sent_length;
static int s_init_calls;
static bool s_have_frame;
static const uint8_t s_frame[] = { 0x02, 0xAA, 0xBB };

static esp_err_t fake_init(void) { ++s_init_calls; return ESP_OK; }

static bool fake_send(const uint8_t *payload, size_t length)
{
    if (length > sizeof s_sent) return false;
    memcpy(s_sent, payload, length);
    s_sent_length = length;
    return true;
}

static bool fake_poll(uint8_t *payload, size_t capacity, size_t *length, int *rssi_dbm)
{
    if (!s_have_frame) return false;
    if (sizeof s_frame > capacity) return false;
    memcpy(payload, s_frame, sizeof s_frame);
    *length = sizeof s_frame;
    *rssi_dbm = -90;
    return true;
}

static uint8_t fake_version(void) { return 0x12; }

static const mesh_radio_t s_fake = { "fake", fake_init, fake_send, fake_poll, fake_version };

int main(void)
{
    /* No backend selected: the default refuses every call. */
    const mesh_radio_t *none = mesh_radio();
    uint8_t buffer[8];
    size_t length = 0;
    int rssi = 0;
    assert(none != NULL && none->name != NULL);
    assert(none->init() != ESP_OK);
    assert(!none->send((const uint8_t *)"x", 1));
    assert(!none->poll(buffer, sizeof buffer, &length, &rssi));
    assert(none->version() == 0);

    mesh_radio_use(&s_fake);
    assert(mesh_radio() == &s_fake);
    assert(mesh_radio()->init() == ESP_OK && s_init_calls == 1);

    assert(mesh_radio()->send((const uint8_t *)"hi", 2));
    assert(s_sent_length == 2 && memcmp(s_sent, "hi", 2) == 0);

    /* Empty until a frame arrives, then exactly that frame and its RSSI. */
    assert(!mesh_radio()->poll(buffer, sizeof buffer, &length, &rssi));
    s_have_frame = true;
    assert(mesh_radio()->poll(buffer, sizeof buffer, &length, &rssi));
    assert(length == sizeof s_frame && memcmp(buffer, s_frame, length) == 0);
    assert(rssi == -90);
    s_have_frame = false;
    assert(!mesh_radio()->poll(buffer, sizeof buffer, &length, &rssi));

    /* A backend that cannot exist is refused, not installed. */
    mesh_radio_use(NULL);
    assert(mesh_radio() != NULL && mesh_radio() != &s_fake);
    assert(!mesh_radio()->poll(buffer, sizeof buffer, &length, &rssi));

    return 0;
}
