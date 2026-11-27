#include "mesh_radio.h"

/* Nothing selected: every call refuses instead of dereferencing NULL. */
static esp_err_t unavailable_init(void) { return ESP_ERR_INVALID_STATE; }
static bool unavailable_send(const uint8_t *payload, size_t length) { (void)payload; (void)length; return false; }
static bool unavailable_poll(uint8_t *payload, size_t capacity, size_t *length, int *rssi_dbm)
{
    (void)payload; (void)capacity; (void)length; (void)rssi_dbm;
    return false;
}
static uint8_t unavailable_version(void) { return 0; }

static const mesh_radio_t s_unavailable = {
    .name = "unavailable",
    .init = unavailable_init,
    .send = unavailable_send,
    .poll = unavailable_poll,
    .version = unavailable_version,
    .settings = NULL,
};

static const mesh_radio_t *s_radio = &s_unavailable;

bool mesh_radio_settings_valid(const mesh_radio_settings_t *settings)
{
    return settings != NULL &&
           settings->frequency_hz >= MESH_RADIO_FREQ_MIN &&
           settings->frequency_hz <= MESH_RADIO_FREQ_MAX &&
           settings->power_dbm >= MESH_RADIO_POWER_MIN &&
           settings->power_dbm <= MESH_RADIO_POWER_MAX;
}

void mesh_radio_use(const mesh_radio_t *radio) { s_radio = radio ? radio : &s_unavailable; }

const mesh_radio_t *mesh_radio(void) { return s_radio; }

bool mesh_radio_settings(mesh_radio_settings_t *out)
{
    return s_radio->settings ? s_radio->settings(out) : false;
}
