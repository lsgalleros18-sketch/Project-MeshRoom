#ifndef MESH_HOST_SEMPHR_H
#define MESH_HOST_SEMPHR_H

#include "freertos/FreeRTOS.h"

typedef uintptr_t SemaphoreHandle_t;

static inline SemaphoreHandle_t xSemaphoreCreateMutex(void) { return (SemaphoreHandle_t)1; }
static inline int xSemaphoreTake(SemaphoreHandle_t s, uint32_t ticks) { (void)s; (void)ticks; return 1; }
static inline int xSemaphoreGive(SemaphoreHandle_t s) { (void)s; return 1; }

#endif
