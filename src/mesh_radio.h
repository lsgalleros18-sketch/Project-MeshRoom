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

typedef struct {
    const char *name;
    esp_err_t (*init)(void);
    bool (*send)(const uint8_t *payload, size_t length);
    /* One received frame into payload, or false when none is pending. */
    bool (*poll)(uint8_t *payload, size_t capacity, size_t *length, int *rssi_dbm);
    uint8_t (*version)(void);
} mesh_radio_t;

/* Select the backend before the radio is used; NULL restores the safe default. */
void mesh_radio_use(const mesh_radio_t *radio);
const mesh_radio_t *mesh_radio(void);

/* Hardware backend. */
const mesh_radio_t *mesh_radio_sx1278(void);

#endif
