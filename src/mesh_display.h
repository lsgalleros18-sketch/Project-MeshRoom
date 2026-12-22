#ifndef MESH_DISPLAY_H
#define MESH_DISPLAY_H

#include <stdbool.h>

/* Optional debug/status display on the ILI9341 panel.
 * Enable with -DMESH_DEBUG_DISPLAY=1 in build flags. When disabled, all calls
 * are no-ops and the firmware behaves as if no display is present. */
#ifndef MESH_DEBUG_DISPLAY
#define MESH_DEBUG_DISPLAY 1
#endif

#if MESH_DEBUG_DISPLAY
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

/* Initialize the display. Returns ESP_OK on success; on failure the display stays
 * disabled and the firmware continues. */
int mesh_display_init(void);

/* Shared transaction-level mutex for the SPI bus shared with the SD card. */
SemaphoreHandle_t mesh_display_spi_mutex(void);

/* Show up to 4 short status lines (max ~26 chars each). */
void mesh_display_status(const char *l1, const char *l2, const char *l3, const char *l4);

/* Draw one received-message summary line at the bottom. */
void mesh_display_message(const char *text);

/* Redraw the status screen from current RTC, radio and SD state. */
void mesh_display_refresh(void);

/* When true, the display shows "Configure the Node" and skips the normal refresh. */
void mesh_display_set_setup_mode(bool enabled);
#else
static inline int mesh_display_init(void) { return 0; }
static inline void mesh_display_status(const char *a, const char *b, const char *c, const char *d) { (void)a;(void)b;(void)c;(void)d; }
static inline void mesh_display_message(const char *t) { (void)t; }
static inline void mesh_display_refresh(void) { }
static inline void mesh_display_set_setup_mode(bool enabled) { (void)enabled; }
#endif

#endif /* MESH_DISPLAY_H */