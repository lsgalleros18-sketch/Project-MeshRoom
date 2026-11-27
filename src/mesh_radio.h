/*
 * Radio transport interface.
 *
 * The mesh code never touches SPI: it sends and polls through this table. The
 * SX1278 backend lives in mesh_radio_sx1278.c; host tests and the future mock
 * transport supply their own.
 */
#ifndef MESH_RADIO_H
#define MESH_RADIO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

/* Operator-settable radio settings. Spreading factor and bandwidth stay
 * compile-time: the airtime budget is calculated for SF7/BW125, so changing them
 * without changing that accounting would silently overspend the duty cycle. */
typedef struct {
    uint32_t frequency_hz;
    uint8_t power_dbm;
} mesh_radio_settings_t;

#define MESH_RADIO_FREQ_MIN 433000000u
#define MESH_RADIO_FREQ_MAX 434790000u
#define MESH_RADIO_POWER_MIN 2
#define MESH_RADIO_POWER_MAX 17
/* The defaults are what a node without stored settings uses. They stay on the
 * frequency existing nodes already use: changing them here would make a mixed
 * pair stop hearing each other. */
#define MESH_RADIO_DEFAULT_FREQ 433000000u
#define MESH_RADIO_DEFAULT_POWER 10

bool mesh_radio_settings_valid(const mesh_radio_settings_t *settings);

/* Ask the selected backend for its live settings; false when it has none. */
bool mesh_radio_settings(mesh_radio_settings_t *out);

typedef struct {
    const char *name;
    esp_err_t (*init)(void);
    bool (*send)(const uint8_t *payload, size_t length);
    /* One received frame into payload, or false when none is pending. */
    bool (*poll)(uint8_t *payload, size_t capacity, size_t *length, int *rssi_dbm);
    uint8_t (*version)(void);
    bool (*settings)(mesh_radio_settings_t *out);
} mesh_radio_t;

/* Select the backend before the radio is used; NULL restores the safe default. */
void mesh_radio_use(const mesh_radio_t *radio);
const mesh_radio_t *mesh_radio(void);

/* Hardware backend. */
const mesh_radio_t *mesh_radio_sx1278(void);

#endif
